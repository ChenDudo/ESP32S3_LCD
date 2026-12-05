#include "usb_probe.h"
#include "usbmux.h"
#include "ncm_host.h"
#include <atomic>
#include <string.h>
#include "usb/usb_host.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"

namespace {
constexpr const char *tag="IPHONE_USB";
constexpr size_t capacity=4096;
usb_host_client_handle_t client;
usb_device_handle_t device;
usb_transfer_t *control;
uint8_t new_address, config_index, config_count;
bool gone, busy, done, timed_out, scanning;
bool transport_started;
unsigned mode_requests, configuration_restarts;
uint8_t found_configuration; // Only descriptors observed in the current enumeration.
uint16_t product;
std::atomic<uint32_t> selected{0}; // PID in high 16 bits, observed bConfigurationValue in low byte.
int64_t deadline;
enum class Stage { header, body, mode } stage;

uint16_t le16(const uint8_t *p) { return uint16_t(p[0])|(uint16_t(p[1])<<8); }
bool filter(const usb_device_desc_t *d,uint8_t *cfg) {
    const uint32_t cached=selected.load();
    if (d->idVendor!=0x05ac) { ESP_LOGW(tag,"Rejected non-Apple VID=%04x PID=%04x",d->idVendor,d->idProduct); return false; }
    if ((cached>>16)==d->idProduct && (cached&255) && (cached&255)<=d->bNumConfigurations) *cfg=cached&255;
    ESP_LOGI(tag,"ENUM Apple PID=%04x configs=%u selected=%u",d->idProduct,d->bNumConfigurations,*cfg);
    return true;
}
void event(const usb_host_client_event_msg_t *e,void *) {
    if (e->event==USB_HOST_CLIENT_EVENT_NEW_DEV) {
        if (!device) new_address=e->new_dev.address;
    } else if (e->event==USB_HOST_CLIENT_EVENT_DEV_GONE && e->dev_gone.dev_hdl==device) gone=true;
}
void completed(usb_transfer_t *) { busy=false; done=true; }

bool request(uint8_t type,uint8_t req,uint16_t value,uint16_t index,uint16_t length,Stage next) {
    if (busy || gone || length>capacity) return false;
    auto *s=reinterpret_cast<usb_setup_packet_t *>(control->data_buffer);
    memset(control->data_buffer,0,capacity+8);
    s->bmRequestType=type; s->bRequest=req; s->wValue=value; s->wIndex=index; s->wLength=length;
    control->device_handle=device; control->bEndpointAddress=0;
    control->num_bytes=length+8; control->callback=completed;
    stage=next; done=false; timed_out=false;
    esp_err_t rc=usb_host_transfer_submit_control(client,control);
    if (rc!=ESP_OK) { ESP_LOGE(tag,"control submit: %s",esp_err_to_name(rc)); scanning=false; return false; }
    busy=true; deadline=esp_timer_get_time()+3000000;
    return true;
}

void next_config() {
    if (config_index<config_count) {
        request(0x80,6,uint16_t(2<<8)|config_index,0,9,Stage::header);
    } else {
        scanning=false;
        uint32_t match=selected.load();
        if (found_configuration && (match>>16)==product && (match&255)==found_configuration) {
            usb_device_info_t info={}; usb_host_device_info(device,&info);
            ESP_LOGI(tag,"CARPLAY_DESCRIPTORS_FOUND config=%lu active=%u",(unsigned long)(match&255),info.bConfigurationValue);
            if (info.bConfigurationValue!=(match&255)) {
                if (configuration_restarts++>=1) { ESP_LOGE(tag,"Configuration selection retry limit; reset board to retry"); return; }
                ESP_LOGI(tag,"Re-enumerating root port with observed configuration");
                ESP_ERROR_CHECK(usb_host_device_close(client,device)); device=nullptr;
                ESP_ERROR_CHECK(usb_host_lib_set_root_port_power(false));
                vTaskDelay(pdMS_TO_TICKS(250));
                ESP_ERROR_CHECK(usb_host_lib_set_root_port_power(true));
            } else {
                esp_err_t e=usbmux_start(client,device);
                transport_started=e==ESP_OK;
                ESP_LOGI(tag,"USBMUX start: %s",esp_err_to_name(e));
                if (e==ESP_OK) ESP_LOGI(tag,"NCM start: %s",esp_err_to_name(ncm_host_start(client,device)));
            }
        } else if (mode_requests<2) {
            ++mode_requests;
            ESP_LOGI(tag,"Requesting DiPlay CarPlay USB mode (C0/52 value=0 index=4 length=1)");
            request(0xc0,0x52,0,4,1,Stage::mode);
        } else {
            ESP_LOGW(tag,"NO_CARPLAY_CONFIG at USB Full Speed; do not assume Android High Speed descriptors are available here");
        }
    }
}

void describe(const uint8_t *p,size_t n) {
    if (n<9 || p[0]<9 || p[1]!=2 || le16(p+2)!=n) { ESP_LOGE(tag,"Invalid configuration header"); return; }
    bool mux=false,ncm=false,valid=true;
    ESP_LOGI(tag,"CONFIG index=%u value=%u bytes=%u interfaces=%u max_power=%umA",config_index,p[5],unsigned(n),p[4],p[8]*2);
    for (size_t pos=0;pos<n;) {
        if (n-pos<2 || p[pos]<2 || p[pos]>n-pos) { valid=false; break; }
        const auto *d=p+pos;
        if (d[1]==4) {
            if (d[0]<9) { valid=false; break; }
            ESP_LOGI(tag," IF %u alt=%u class=%02x/%02x/%02x endpoints=%u",d[2],d[3],d[5],d[6],d[7],d[4]);
            mux|=d[5]==0xff && d[6]==0xfe && d[7]==2;
            ncm|=d[5]==2 && d[6]==0x0d;
        } else if (d[1]==5) {
            if (d[0]<7) { valid=false; break; }
            unsigned mps=le16(d+4)&0x7ff;
            ESP_LOGI(tag," EP %02x type=%u MPS=%u interval=%u",d[2],d[3]&3,mps,d[6]);
            if ((d[3]&3)==2 && (mps!=8 && mps!=16 && mps!=32 && mps!=64)) {
                valid=false; ESP_LOGE(tag,"Bulk MPS incompatible with S3 Full Speed");
            }
        }
        pos+=d[0];
    }
    if (!valid) ESP_LOGE(tag,"Malformed/unsupported descriptor; configuration not selected");
    else if (mux && ncm && p[5]) { found_configuration=p[5]; selected.store((uint32_t(product)<<16)|p[5]); }
}

void client_task(void *) {
    usb_host_client_config_t cfg={}; cfg.max_num_event_msg=8; cfg.async.client_event_callback=event;
    ESP_ERROR_CHECK(usb_host_client_register(&cfg,&client));
    ESP_ERROR_CHECK(usb_host_transfer_alloc(capacity+8,0,&control));
    for (;;) {
        usb_host_client_handle_events(client,pdMS_TO_TICKS(20));
        if (gone) {
            usbmux_disconnect();
            ncm_host_disconnect();
            if (busy || !usbmux_drained() || !ncm_host_drained()) continue; // Keep DMA buffers alive until cancellation callback arrives.
            ncm_host_release();
            usbmux_release();
            ESP_LOGI(tag,"DETACHED");
            if (transport_started) {
                // A user disconnect after a claimed transport starts a new
                // attachment attempt. Keep mode-switch re-enumerations bounded
                // within an attempt, while allowing the next physical reconnect.
                mode_requests=configuration_restarts=0;
                selected.store(0);
                transport_started=false;
                ESP_LOGI(tag,"Transport detached; discovery retry budget reset");
            }
            ESP_ERROR_CHECK(usb_host_device_close(client,device));
            device=nullptr; gone=false; done=false; scanning=false; new_address=0;
            continue;
        }
        usbmux_poll();
        ncm_host_poll();
        if (busy && !timed_out && esp_timer_get_time()>deadline) {
            timed_out=true;
            // IDF 5.5 has no control-transfer timeout/cancel API. Never free an in-flight URB.
            ESP_LOGE(tag,"CONTROL_TIMEOUT: unplug phone to cancel pending transfer safely");
        }
        if (new_address && !device) {
            uint8_t address=new_address; new_address=0;
            if (usb_host_device_open(client,address,&device)!=ESP_OK) { device=nullptr; continue; }
            const usb_device_desc_t *d=nullptr;
            ESP_ERROR_CHECK(usb_host_get_device_descriptor(device,&d));
            usb_device_info_t info={}; ESP_ERROR_CHECK(usb_host_device_info(device,&info));
            product=d->idProduct; config_count=d->bNumConfigurations; config_index=0; found_configuration=0;
            ESP_LOGI(tag,"ATTACHED VID=%04x PID=%04x speed=%s EP0=%u active=%u",d->idVendor,product,info.speed==USB_SPEED_FULL?"FULL (12 Mbit/s)":"LOW",d->bMaxPacketSize0,info.bConfigurationValue);
            scanning=true; next_config();
        }
        if (done) {
            done=false;
            int n=control->actual_num_bytes-8;
            const auto *p=control->data_buffer+8;
            if (control->status!=USB_TRANSFER_STATUS_COMPLETED || n<0) {
                ESP_LOGW(tag,"Control result status=%d actual=%d",int(control->status),control->actual_num_bytes);
                scanning=false;
            } else if (stage==Stage::header) {
                if (n<9 || p[1]!=2 || le16(p+2)<9 || le16(p+2)>capacity) {
                    ESP_LOGE(tag,"Invalid/oversize config descriptor"); scanning=false;
                } else request(0x80,6,uint16_t(2<<8)|config_index,0,le16(p+2),Stage::body);
            } else if (stage==Stage::body) {
                describe(p,size_t(n)); ++config_index; next_config();
            } else {
                ESP_LOGI(tag,"MODE_REQUEST completed bytes=%d; awaiting phone re-enumeration (reconnect if necessary)",n);
            }
        }
    }
}
void daemon_task(void *) {
    int64_t last_status=0;
    for (;;) {
        uint32_t flags=0; usb_host_lib_handle_events(pdMS_TO_TICKS(100),&flags);
        if (esp_timer_get_time()-last_status>10000000) {
            usb_host_lib_info_t info={}; usb_host_lib_info(&info);
            ESP_LOGI(tag,"STATUS enumerated_devices=%d clients=%d",info.num_devices,info.num_clients);
            last_status=esp_timer_get_time();
        }
    }
}
}

esp_err_t usb_probe_start() {
    usb_host_config_t c={}; c.intr_flags=ESP_INTR_FLAG_LEVEL1; c.enum_filter_cb=filter; c.root_port_unpowered=true;
    esp_err_t rc=usb_host_install(&c);
    if (rc!=ESP_OK) return rc;
    vTaskDelay(pdMS_TO_TICKS(100));
    rc=usb_host_lib_set_root_port_power(true);
    if (rc!=ESP_OK) return rc;
    if (xTaskCreatePinnedToCore(daemon_task,"usb_daemon",4096,nullptr,18,nullptr,0)!=pdPASS) return ESP_ERR_NO_MEM;
    if (xTaskCreatePinnedToCore(client_task,"iphone_usb",6144,nullptr,10,nullptr,0)!=pdPASS) return ESP_ERR_NO_MEM;
    ESP_LOGI(tag,"Host ready GPIO19=D- GPIO20=D+. VBUS requires external hardware; no assumed GPIO switch.");
    return ESP_OK;
}
