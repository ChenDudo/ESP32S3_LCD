// Native regression tests for the exact header used by the firmware.
#include "lockdown_reply.h"

// Freestanding Windows runner: satisfy compiler-generated array initialization
// without installing or linking a separate C runtime.
extern "C" void *memset(void *destination, int value, size_t size) {
    auto *bytes = static_cast<volatile uint8_t *>(destination);
    for (size_t i=0;i<size;++i) bytes[i]=uint8_t(value);
    return destination;
}

static lockdown::QueryTypeReply reply;
static uint8_t packet[lockdown::QueryTypeReply::capacity + 5];

static size_t pack(const char *body) {
    size_t n = 0;
    while (body[n]) ++n;
    packet[0] = uint8_t(n >> 24); packet[1] = uint8_t(n >> 16);
    packet[2] = uint8_t(n >> 8); packet[3] = uint8_t(n);
    for (size_t i = 0; i < n; ++i) packet[i + 4] = uint8_t(body[i]);
    return n + 4;
}

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

extern "C" int main() {
    using Result = lockdown::QueryTypeReply::Result;
    const char *valid = "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>"
        "<key>Type</key>\r\n\t <string>com.apple.mobile.lockdown</string></dict></plist>";
    size_t n = pack(valid);
    // Every possible split, including splits inside the four-byte prefix.
    for (size_t split = 0; split < n; ++split) {
        reply.reset();
        CHECK(reply.append(packet, split) == Result::incomplete);
        CHECK(!reply.is_lockdown_service());
        CHECK(reply.append(packet + split, n - split) == Result::complete);
        CHECK(reply.is_lockdown_service());
        CHECK(reply.body_size() == n - 4);
    }
    // Repeated short TCP payloads rather than two idealized large packets.
    for (size_t chunk = 1; chunk <= 32; ++chunk) {
        reply.reset();
        for (size_t pos = 0; pos < n;) {
            size_t take = n - pos < chunk ? n - pos : chunk;
            Result result = reply.append(packet + pos, take);
            pos += take;
            CHECK(result == (pos == n ? Result::complete : Result::incomplete));
        }
        CHECK(reply.is_lockdown_service());
    }
    reply.reset();
    CHECK(reply.append(packet, n - 1) == Result::incomplete);
    CHECK(!reply.is_lockdown_service());
    CHECK(reply.append(packet + n - 1, 1) == Result::complete);
    CHECK(reply.append(packet, 1) == Result::invalid); // No pipelined query outstanding.
    CHECK(!reply.is_lockdown_service());
    CHECK(reply.append(nullptr, 0) == Result::invalid); // Failure is sticky until reset.

    reply.reset();
    uint8_t zero[] = {0, 0, 0, 0};
    CHECK(reply.append(zero, 4) == Result::invalid);
    reply.reset();
    uint8_t huge[] = {0xff, 0xff, 0xff, 0xff};
    CHECK(reply.append(huge, 4) == Result::invalid);
    reply.reset();
    CHECK(reply.append(nullptr, 1) == Result::invalid);
    reply.reset();
    CHECK(reply.append(packet, sizeof(packet)) == Result::invalid);

    n = pack("<plist><dict><key>Type</key><string>another.service</string></dict></plist>");
    reply.reset(); CHECK(reply.append(packet, n) == Result::complete);
    CHECK(!reply.is_lockdown_service());
    n = pack("<plist><dict><key>Error</key><string>PasswordProtected</string>"
        "<key>Type</key><string>com.apple.mobile.lockdown</string></dict></plist>");
    reply.reset(); CHECK(reply.append(packet, n) == Result::complete);
    CHECK(!reply.is_lockdown_service());
    n = pack("<key>Type</key><string>com.apple.mobile.lockdown</string>");
    reply.reset(); CHECK(reply.append(packet, n) == Result::complete);
    CHECK(!reply.is_lockdown_service());
    n = pack("bplist00");
    reply.reset(); CHECK(reply.append(packet, n) == Result::complete);
    CHECK(!reply.is_lockdown_service()); // XML diagnostic does not advertise binary plist support.

    // Maximum bounded body is accepted without a buffer overrun.
    reply.reset();
    packet[0]=0; packet[1]=0; packet[2]=0x20; packet[3]=0;
    for (size_t i=4;i<sizeof(packet);++i) packet[i]='x';
    CHECK(reply.append(packet, lockdown::QueryTypeReply::capacity + 4) == Result::complete);
    CHECK(!reply.is_lockdown_service());
    return 0;
}
