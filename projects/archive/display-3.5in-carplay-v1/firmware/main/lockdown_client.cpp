// SPDX-License-Identifier: GPL-3.0-or-later
// Wired flow and pair-record certificate profile follow local DiPlay transport.
#include "lockdown_client.h"
#include "mux_channels.h"
#include "iap2_client.h"
#include <string>
#include <vector>
#include <memory>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "bootloader_random.h"
#include "nvs.h"
#include "mbedtls/base64.h"
#include "mbedtls/error.h"
#include "mbedtls/pk.h"
#include "mbedtls/rsa.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/platform_util.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {
constexpr char tag[]="LOCKDOWN";
constexpr uint32_t legacy_record_magic=0x43505231, record_magic=0x43505232;
struct PairRecord {
    uint32_t magic;
    uint8_t trusted;
    uint8_t phone_key_hash[32];
    char host_id[37], buid[37];
    char root_key[2048], root_cert[1536], host_cert[1536], device_cert[1536];
};
int random_bytes(void *,unsigned char *out,size_t n) { esp_fill_random(out,n); return 0; }
void uuid(char out[37]) {
    uint8_t bytes[16]; esp_fill_random(bytes,sizeof(bytes)); bytes[6]=(bytes[6]&15)|64; bytes[8]=(bytes[8]&63)|128;
    constexpr char hex[]="0123456789ABCDEF";
    unsigned pos=0;
    for (unsigned i=0;i<16;++i) {
        if (i==4 || i==6 || i==8 || i==10) out[pos++]='-';
        out[pos++]=hex[bytes[i]>>4]; out[pos++]=hex[bytes[i]&15];
    }
    out[pos]=0;
}
bool key_hash(mbedtls_pk_context *key,uint8_t out[32]) {
    uint8_t der[1024]; int n=mbedtls_pk_write_pubkey_der(key,der,sizeof(der));
    return n>0 && mbedtls_sha256(der+sizeof(der)-n,n,out,0)==0;
}
bool valid_record(const PairRecord &r) {
    return (r.magic==record_magic || r.magic==legacy_record_magic) && r.trusted<=1 &&
        strnlen(r.host_id,sizeof(r.host_id))==36 && strnlen(r.buid,sizeof(r.buid))==36 &&
        strnlen(r.root_key,sizeof(r.root_key))<sizeof(r.root_key) &&
        strnlen(r.root_cert,sizeof(r.root_cert))<sizeof(r.root_cert) &&
        strnlen(r.host_cert,sizeof(r.host_cert))<sizeof(r.host_cert) &&
        strnlen(r.device_cert,sizeof(r.device_cert))<sizeof(r.device_cert) && r.root_key[0] && r.root_cert[0];
}
bool save(const PairRecord &r);
bool load(PairRecord &r) {
    nvs_handle_t handle;
    esp_err_t e=nvs_open_from_partition("pairing","carplay_pair",NVS_READONLY,&handle);
    if (e==ESP_OK) {
        size_t n=sizeof(r); e=nvs_get_blob(handle,"record",&r,&n); nvs_close(handle);
        if (e==ESP_OK && n==sizeof(r) && valid_record(r)) return true;
    }
    // Migrate the identity created by the first bring-up build without erasing
    // unrelated default-NVS data or changing the host already trusted by iOS.
    if (nvs_open("carplay_pair",NVS_READONLY,&handle)!=ESP_OK) return false;
    size_t n=sizeof(r); e=nvs_get_blob(handle,"record",&r,&n); nvs_close(handle);
    if (e!=ESP_OK || n!=sizeof(r) || !valid_record(r)) return false;
    ESP_LOGI(tag,"Migrating existing pair identity to dedicated NVS partition");
    return save(r);
}
bool save(const PairRecord &r) {
    nvs_handle_t handle; esp_err_t e=nvs_open_from_partition("pairing","carplay_pair",NVS_READWRITE,&handle);
    if (e==ESP_OK) {
        e=nvs_set_blob(handle,"record",&r,sizeof(r));
        if (e==ESP_OK) e=nvs_commit(handle);
        nvs_close(handle);
    }
    if (e!=ESP_OK) ESP_LOGE(tag,"Pair identity persistence failed: %s",esp_err_to_name(e));
    return e==ESP_OK;
}
struct Keys {
    mbedtls_pk_context root,host,device;
    Keys() { mbedtls_pk_init(&root); mbedtls_pk_init(&host); mbedtls_pk_init(&device); }
    ~Keys() { mbedtls_pk_free(&root); mbedtls_pk_free(&host); mbedtls_pk_free(&device); }
};
bool certificate(mbedtls_pk_context *subject,mbedtls_pk_context *root,const char *subject_name,bool ca,bool ski,char *out,size_t size) {
    mbedtls_x509write_cert crt; mbedtls_x509write_crt_init(&crt);
    mbedtls_x509write_crt_set_version(&crt,MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt,MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt,subject);
    mbedtls_x509write_crt_set_issuer_key(&crt,root);
    // mbedTLS rejects Android's empty issuer Name. Use explicit names while
    // preserving the RSA keys and host identifiers when migrating that profile.
    unsigned char serial=0;
    int rc=mbedtls_x509write_crt_set_issuer_name(&crt,"CN=Carplay_S3 Root");
    if (!rc) rc=mbedtls_x509write_crt_set_subject_name(&crt,subject_name);
    if (!rc) rc=mbedtls_x509write_crt_set_serial_raw(&crt,&serial,1);
    if (!rc) rc=mbedtls_x509write_crt_set_validity(&crt,"20250101000000","20360101000000");
    if (!rc) rc=mbedtls_x509write_crt_set_basic_constraints(&crt,ca,-1);
    if (!rc && !ca) rc=mbedtls_x509write_crt_set_key_usage(&crt,MBEDTLS_X509_KU_DIGITAL_SIGNATURE|MBEDTLS_X509_KU_KEY_ENCIPHERMENT);
    if (!rc && ski) rc=mbedtls_x509write_crt_set_subject_key_identifier(&crt);
    if (!rc) rc=mbedtls_x509write_crt_pem(&crt,reinterpret_cast<uint8_t *>(out),size,random_bytes,nullptr);
    mbedtls_x509write_crt_free(&crt);
    if (rc) ESP_LOGE(tag,"Pair certificate generation failed: -0x%x",-rc);
    return rc==0;
}
bool make_record(PairRecord &r,const std::string &phone_public_key) {
    Keys keys;
    int rc=mbedtls_pk_parse_public_key(&keys.device,reinterpret_cast<const uint8_t *>(phone_public_key.c_str()),phone_public_key.size()+1);
    if (rc || !mbedtls_pk_can_do(&keys.device,MBEDTLS_PK_RSA) || mbedtls_pk_get_bitlen(&keys.device)!=2048) {
        ESP_LOGE(tag,"Unsupported phone pairing public key"); return false;
    }
    uint8_t hash[32]; if (!key_hash(&keys.device,hash)) return false;
    char host_id[37]={}, buid[37]={};
    bool reuse=valid_record(r) && !memcmp(hash,r.phone_key_hash,32) &&
        mbedtls_pk_parse_key(&keys.root,reinterpret_cast<const uint8_t *>(r.root_key),strlen(r.root_key)+1,nullptr,0,random_bytes,nullptr)==0;
    if (reuse) { memcpy(host_id,r.host_id,sizeof(host_id)); memcpy(buid,r.buid,sizeof(buid)); }
    memset(&r,0,sizeof(r)); r.magic=record_magic;
    if (reuse) { memcpy(r.host_id,host_id,sizeof(host_id)); memcpy(r.buid,buid,sizeof(buid)); }
    else { uuid(r.host_id); uuid(r.buid); }
    memcpy(r.phone_key_hash,hash,32);
    ESP_LOGI(tag,"Generating local RSA pair identity; keep phone connected");
    rc=0;
    if (!reuse) {
        rc=mbedtls_pk_setup(&keys.root,mbedtls_pk_info_from_type(MBEDTLS_PK_RSA));
        if (!rc) rc=mbedtls_rsa_gen_key(mbedtls_pk_rsa(keys.root),random_bytes,nullptr,2048,65537);
    }
    vTaskDelay(1);
    if (!rc) rc=mbedtls_pk_setup(&keys.host,mbedtls_pk_info_from_type(MBEDTLS_PK_RSA));
    if (!rc) rc=mbedtls_rsa_gen_key(mbedtls_pk_rsa(keys.host),random_bytes,nullptr,2048,65537);
    if (!rc) rc=mbedtls_pk_write_key_pem(&keys.root,reinterpret_cast<uint8_t *>(r.root_key),sizeof(r.root_key));
    if (rc) { ESP_LOGE(tag,"RSA pair identity generation failed: -0x%x",-rc); return false; }
    if (!certificate(&keys.root,&keys.root,"CN=Carplay_S3 Root",true,false,r.root_cert,sizeof(r.root_cert)) ||
        !certificate(&keys.host,&keys.root,"CN=Carplay_S3 Host",false,false,r.host_cert,sizeof(r.host_cert)) ||
        !certificate(&keys.device,&keys.root,"CN=Carplay_S3 Phone",false,true,r.device_cert,sizeof(r.device_cert))) return false;
    for (const char *pem:{r.root_cert,r.host_cert,r.device_cert}) {
        mbedtls_x509_crt check; mbedtls_x509_crt_init(&check);
        rc=mbedtls_x509_crt_parse(&check,reinterpret_cast<const uint8_t *>(pem),strlen(pem)+1);
        mbedtls_x509_crt_free(&check);
        if (rc) { ESP_LOGE(tag,"Generated certificate self-check failed: -0x%x",-rc); return false; }
    }
    ESP_LOGI(tag,"Local pair identity generated; no key material is logged");
    return save(r);
}

bool whitespace(char c) { return c==' ' || c=='\n' || c=='\r' || c=='\t'; }
bool value_position(const std::string &xml,const char *key,size_t &pos) {
    std::string needle=std::string("<key>")+key+"</key>";
    pos=xml.find(needle);
    if (pos==std::string::npos) return false;
    pos+=needle.size();
    while (pos<xml.size() && whitespace(xml[pos])) ++pos;
    return pos<xml.size();
}
bool text_value(const std::string &xml,const char *key,const char *type,std::string &out) {
    size_t pos;
    if (!value_position(xml,key,pos)) return false;
    std::string open=std::string("<")+type+">", close=std::string("</")+type+">";
    if (xml.compare(pos,open.size(),open)!=0) return false;
    pos+=open.size(); size_t end=xml.find(close,pos);
    if (end==std::string::npos) return false;
    out=xml.substr(pos,end-pos); return true;
}
bool boolean_value(const std::string &xml,const char *key,bool &out) {
    size_t pos; if (!value_position(xml,key,pos)) return false;
    if (xml.compare(pos,7,"<true/>")==0 || xml.compare(pos,8,"<true />")==0) { out=true; return true; }
    if (xml.compare(pos,8,"<false/>")==0 || xml.compare(pos,9,"<false />")==0) { out=false; return true; }
    return false;
}
std::string error_value(const std::string &xml) {
    size_t pos; if (!value_position(xml,"Error",pos)) return {};
    std::string text;
    if (!text_value(xml,"Error","string",text) || text.empty() || text.size()>64) return "UnrecognizedRemoteError";
    for (char c:text) if (!((c>='A'&&c<='Z') || (c>='a'&&c<='z') || (c>='0'&&c<='9') || c=='_')) return "UnrecognizedRemoteError";
    return text;
}
std::string data_element(const char *key,const char *pem) {
    size_t n=strlen(pem), written=0;
    std::vector<uint8_t> encoded((n+2)/3*4+1);
    if (mbedtls_base64_encode(encoded.data(),encoded.size(),&written,reinterpret_cast<const uint8_t *>(pem),n)!=0) return {};
    return std::string("<key>")+key+"</key><data>"+std::string(reinterpret_cast<char *>(encoded.data()),written)+"</data>";
}
std::string wrap(const std::string &body) {
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><dict>"+body+"</dict></plist>";
}
constexpr char label[]="<key>Label</key><string>Carplay_S3</string>";

class Stream {
public:
    uint32_t token;
    explicit Stream(uint32_t value):token(value) {}
    virtual ~Stream() { if (token) mux_stream_close(token); }
    virtual int read(uint8_t *out,size_t size,unsigned timeout_ms) { return mux_stream_read(token,out,size,timeout_ms); }
    virtual bool write(const uint8_t *data,size_t size) { return mux_stream_write(token,data,size); }
    bool exact(uint8_t *out,size_t size,unsigned timeout_ms) {
        int64_t end=esp_timer_get_time()+int64_t(timeout_ms)*1000;
        size_t pos=0;
        while (pos<size && esp_timer_get_time()<end) {
            int n=read(out+pos,size-pos,100);
            if (n<0) return false;
            pos+=n;
        }
        return pos==size;
    }
};
bool request(Stream &stream,const std::string &body,std::string &reply,unsigned timeout=10000) {
    std::string xml=wrap(body);
    uint32_t size=xml.size(); uint8_t header[4]={uint8_t(size>>24),uint8_t(size>>16),uint8_t(size>>8),uint8_t(size)};
    if (!stream.write(header,4) || !stream.write(reinterpret_cast<const uint8_t *>(xml.data()),xml.size()) || !stream.exact(header,4,timeout)) {
        ESP_LOGE(tag,"Plist request transport failed"); return false;
    }
    size=uint32_t(header[0])<<24|uint32_t(header[1])<<16|uint32_t(header[2])<<8|header[3];
    if (!size || size>32768) { ESP_LOGE(tag,"Invalid plist response length"); return false; }
    reply.resize(size);
    if (!stream.exact(reinterpret_cast<uint8_t *>(reply.data()),size,timeout) || reply.find("</plist>")==std::string::npos) {
        ESP_LOGE(tag,"Incomplete or unsupported plist response"); return false;
    }
    return true;
}
bool set_buid(Stream &stream,const PairRecord &r) {
    std::string reply;
    return request(stream,std::string(label)+"<key>Request</key><string>SetValue</string><key>Key</key><string>UntrustedHostBUID</string><key>Value</key><string>"+r.buid+"</string>",reply) && error_value(reply).empty();
}
bool get_public_key(Stream &stream,std::string &key) {
    std::string reply, encoded;
    if (!request(stream,std::string(label)+"<key>Request</key><string>GetValue</string><key>Key</key><string>DevicePublicKey</string>",reply) ||
        !error_value(reply).empty() || !text_value(reply,"Value","data",encoded)) {
        ESP_LOGE(tag,"DevicePublicKey unavailable; phone must be unlocked"); return false;
    }
    std::string clean; for (char c:encoded) if (!whitespace(c)) clean+=c;
    std::vector<uint8_t> decoded(clean.size()+1); size_t n=0;
    if (mbedtls_base64_decode(decoded.data(),decoded.size(),&n,reinterpret_cast<const uint8_t *>(clean.data()),clean.size())!=0) return false;
    key.assign(reinterpret_cast<char *>(decoded.data()),n); return true;
}

class TlsStream final : public Stream {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config config;
    mbedtls_x509_crt cert;
    mbedtls_pk_context key;
    uint8_t expected_key[32];
    static int send_cb(void *ctx,const uint8_t *data,size_t size) {
        auto *self=static_cast<TlsStream *>(ctx);
        return mux_stream_write(self->token,data,size)?int(size):MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    static int recv_cb(void *ctx,uint8_t *data,size_t size) {
        auto *self=static_cast<TlsStream *>(ctx);
        int n=mux_stream_read(self->token,data,size,20);
        return n>0?n:(n<0?MBEDTLS_ERR_SSL_CONN_EOF:MBEDTLS_ERR_SSL_WANT_READ);
    }
    static int verify_cb(void *ctx,mbedtls_x509_crt *crt,int depth,uint32_t *flags) {
        auto *self=static_cast<TlsStream *>(ctx);
        if (!depth) {
            uint8_t hash[32];
            if (!key_hash(&crt->pk,hash) || memcmp(hash,self->expected_key,32)) return MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
        }
        // Dedicated USB channel: identity is the exact key obtained from this
        // phone before Pair, not Internet CA/hostname or the board's unset clock.
        *flags=0;
        return 0;
    }
public:
    explicit TlsStream(uint32_t id):Stream(id) {
        mbedtls_ssl_init(&ssl); mbedtls_ssl_config_init(&config); mbedtls_x509_crt_init(&cert); mbedtls_pk_init(&key);
    }
    ~TlsStream() override {
        mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&config); mbedtls_x509_crt_free(&cert); mbedtls_pk_free(&key);
    }
    bool start(const PairRecord &r) {
        memcpy(expected_key,r.phone_key_hash,32);
        int rc=mbedtls_x509_crt_parse(&cert,reinterpret_cast<const uint8_t *>(r.root_cert),strlen(r.root_cert)+1);
        if (!rc) rc=mbedtls_pk_parse_key(&key,reinterpret_cast<const uint8_t *>(r.root_key),strlen(r.root_key)+1,nullptr,0,random_bytes,nullptr);
        if (!rc) rc=mbedtls_ssl_config_defaults(&config,MBEDTLS_SSL_IS_CLIENT,MBEDTLS_SSL_TRANSPORT_STREAM,MBEDTLS_SSL_PRESET_DEFAULT);
        if (rc) { ESP_LOGE(tag,"TLS configuration failed: -0x%x",-rc); return false; }
        mbedtls_ssl_conf_rng(&config,random_bytes,nullptr);
        mbedtls_ssl_conf_ca_chain(&config,&cert,nullptr);
        mbedtls_ssl_conf_authmode(&config,MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_verify(&config,verify_cb,this);
        mbedtls_ssl_conf_min_tls_version(&config,MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_max_tls_version(&config,MBEDTLS_SSL_VERSION_TLS1_2);
        rc=mbedtls_ssl_conf_own_cert(&config,&cert,&key);
        if (!rc) rc=mbedtls_ssl_setup(&ssl,&config);
        // mbedTLS 3.6 requires an explicit peer name with VERIFY_REQUIRED.
        // This USB-only connection still authenticates the pinned phone key in
        // verify_cb; this name does not perform DNS or select another device.
        if (!rc) rc=mbedtls_ssl_set_hostname(&ssl,"Device");
        if (rc) { ESP_LOGE(tag,"TLS setup failed: -0x%x",-rc); return false; }
        mbedtls_ssl_set_bio(&ssl,this,send_cb,recv_cb,nullptr);
        int64_t end=esp_timer_get_time()+20000000;
        do {
            rc=mbedtls_ssl_handshake(&ssl);
            if (!rc) { ESP_LOGI(tag,"TLS_READY version=%s cipher=%s",mbedtls_ssl_get_version(&ssl),mbedtls_ssl_get_ciphersuite(&ssl)); return true; }
            if (rc!=MBEDTLS_ERR_SSL_WANT_READ && rc!=MBEDTLS_ERR_SSL_WANT_WRITE) break;
            vTaskDelay(1);
        } while (esp_timer_get_time()<end);
        char detail[160]; mbedtls_strerror(rc,detail,sizeof(detail));
        ESP_LOGE(tag,"TLS handshake failed: -0x%x %s",-rc,detail); return false;
    }
    int read(uint8_t *out,size_t size,unsigned timeout_ms) override {
        int64_t end=esp_timer_get_time()+int64_t(timeout_ms)*1000;
        do {
            int n=mbedtls_ssl_read(&ssl,out,size);
            if (n>0) return n;
            if (n!=MBEDTLS_ERR_SSL_WANT_READ && n!=MBEDTLS_ERR_SSL_WANT_WRITE) return -1;
            vTaskDelay(1);
        } while (esp_timer_get_time()<end);
        return 0;
    }
    bool write(const uint8_t *data,size_t size) override {
        size_t pos=0; int64_t end=esp_timer_get_time()+10000000;
        while (pos<size && esp_timer_get_time()<end) {
            size_t chunk=size-pos>2048?2048:size-pos;
            int n=mbedtls_ssl_write(&ssl,data+pos,chunk);
            if (n>0) pos+=n;
            else if (n!=MBEDTLS_ERR_SSL_WANT_READ && n!=MBEDTLS_ERR_SSL_WANT_WRITE) return false;
            else vTaskDelay(1);
        }
        return pos==size;
    }
};

bool pair_phone(PairRecord &r,uint32_t epoch) {
    std::string body=std::string(label)+"<key>Request</key><string>Pair</string><key>ProtocolVersion</key><string>2</string>"
        "<key>PairingOptions</key><dict><key>ExtendedPairingErrors</key><true/></dict><key>PairRecord</key><dict>"+
        data_element("DeviceCertificate",r.device_cert)+data_element("HostCertificate",r.host_cert)+
        data_element("RootCertificate",r.root_cert)+"<key>HostID</key><string>"+r.host_id+"</string><key>SystemBUID</key><string>"+r.buid+"</string></dict>";
    int64_t end=esp_timer_get_time()+180000000;
    std::string reported_error;
    while (mux_transport_alive(epoch) && esp_timer_get_time()<end) {
        uint32_t id=mux_stream_open(62078,epoch); if (!id) return false;
        Stream stream(id); std::string reply;
        if (!set_buid(stream,r) || !request(stream,body,reply,15000)) return false;
        std::string error=error_value(reply);
        if (error.empty()) { r.trusted=1; if (!save(r)) return false; ESP_LOGI(tag,"PAIR_OK identity saved for this phone"); return true; }
        if (error!="PairingDialogResponsePending" && error!="PasswordProtected") { ESP_LOGE(tag,"Pair rejected: %s",error.c_str()); return false; }
        if (reported_error!=error) {
            ESP_LOGW(tag,"%s: unlock phone and confirm Trust on the phone",error=="PasswordProtected"?"WAITING_FOR_UNLOCK":"TRUST_PENDING");
            reported_error=error;
        }
        mux_stream_close(stream.token); stream.token=0;
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGE(tag,"Pairing wait ended"); return false;
}

void session(PairRecord &r,uint32_t epoch) {
    uint32_t id=mux_stream_open(62078,epoch); if (!id) { ESP_LOGE(tag,"Session TCP open failed"); return; }
    auto tls=std::make_unique<TlsStream>(id);
    // TLS transport still starts in plaintext for StartSession.
    Stream plaintext(id); std::string reply;
    bool ok=request(plaintext,std::string(label)+"<key>Request</key><string>StartSession</string><key>HostID</key><string>"+
        r.host_id+"</string><key>SystemBUID</key><string>"+r.buid+"</string>",reply);
    plaintext.token=0;
    if (!ok) return;
    std::string error=error_value(reply);
    if (!error.empty()) {
        ESP_LOGE(tag,"StartSession rejected: %s",error.c_str());
        if (error=="InvalidHostID" || error=="InvalidPairRecord") { r.trusted=0; save(r); }
        return;
    }
    bool ssl=false;
    if (!boolean_value(reply,"EnableSessionSSL",ssl) || !ssl) { ESP_LOGE(tag,"StartSession did not enable TLS"); return; }
    if (!tls->start(r)) return;
    if (!request(*tls,"<key>Request</key><string>StartService</string><key>Service</key><string>com.apple.carkit.service</string>",reply)) return;
    error=error_value(reply);
    if (!error.empty()) { ESP_LOGE(tag,"StartService rejected: %s",error.c_str()); return; }
    std::string port_text;
    if (!text_value(reply,"Port","integer",port_text) || port_text.empty()) { ESP_LOGE(tag,"Missing CarKit port"); return; }
    uint32_t port=0;
    for (char c:port_text) {
        if (c<'0' || c>'9' || port>6553) { ESP_LOGE(tag,"Invalid CarKit port"); return; }
        port=port*10+unsigned(c-'0');
    }
    if (!port || port>65535) return;
    bool service_ssl=false; boolean_value(reply,"EnableServiceSSL",service_ssl);
    id=mux_stream_open(uint16_t(port),epoch); if (!id) { ESP_LOGE(tag,"CarKit TCP open failed"); return; }
    std::unique_ptr<Stream> service;
    if (service_ssl) {
        auto encrypted=std::make_unique<TlsStream>(id);
        if (!encrypted->start(r)) return;
        service=std::move(encrypted);
    } else service=std::make_unique<Stream>(id);
    ESP_LOGI(tag,"CARKIT_SERVICE_READY encrypted=%s; iAP2 authentication is pending",service_ssl?"yes":"no");
    Iap2Transport transport{
        service.get(),
        [](void *ctx,const uint8_t *p,size_t n) { return static_cast<Stream *>(ctx)->write(p,n); },
        [](void *ctx,uint8_t *p,size_t n,unsigned timeout) { return static_cast<Stream *>(ctx)->read(p,n,timeout); }
    };
    // Keep the owning Lockdown TLS session alive throughout the iAP2 control loop.
    iap2_client_run(transport,epoch);
}
}

void lockdown_client_run(uint32_t epoch) {
    // This wired-only firmware does not initialize RF or ADC drivers. Keep a
    // physical entropy source active for key generation and TLS, then release it
    // before any subsequent worker or future RF/ADC application can start.
    struct EntropySource {
        EntropySource() { bootloader_random_enable(); }
        ~EntropySource() { bootloader_random_disable(); }
    } entropy;
    auto *record=static_cast<PairRecord *>(heap_caps_calloc(1,sizeof(PairRecord),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if (!record) { ESP_LOGE(tag,"Pair record allocation failed"); return; }
    bool loaded=load(*record);
    if (!loaded) { uuid(record->host_id); uuid(record->buid); }
    uint32_t id=mux_stream_open(62078,epoch);
    if (id) {
        std::string public_key;
        {
            Stream initial(id);
            if (!set_buid(initial,*record) || !get_public_key(initial,public_key)) public_key.clear();
        }
        if (!public_key.empty()) {
            Keys keys; uint8_t hash[32];
            int rc=mbedtls_pk_parse_public_key(&keys.device,reinterpret_cast<const uint8_t *>(public_key.c_str()),public_key.size()+1);
            bool same=loaded && record->magic==record_magic && !rc && key_hash(&keys.device,hash) && !memcmp(hash,record->phone_key_hash,32);
            if (same) ESP_LOGI(tag,"PAIR_RECORD_REUSED phone key matched; trusted=%s",record->trusted?"yes":"pending");
            if (same || make_record(*record,public_key)) {
                if ((record->trusted || pair_phone(*record,epoch)) && mux_transport_alive(epoch)) session(*record,epoch);
            }
        }
    } else ESP_LOGE(tag,"Could not open pairing connection");
    mbedtls_platform_zeroize(record,sizeof(*record)); free(record);
    ESP_LOGI(tag,"Lockdown worker ended");
}
