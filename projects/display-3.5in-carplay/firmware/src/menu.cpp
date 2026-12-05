#include "menu.h"
#include "menu_input.h"
#include "display.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
extern "C" {
#include "airplay_control_port.h"
#include "airplay_media_bridge.h"
#include "carplay_video_profile.h"
#include "airplay_host_ui.h"
}
#include <string.h>
#include <initializer_list>

static i2c_master_dev_handle_t touch;
static uint8_t last_hid_report[12]={0,0,0,0,0,0,1,0,0,0,0,0};
static bool read_reg(uint16_t reg,uint8_t *out,size_t len) {
    uint8_t address[]={uint8_t(reg>>8),uint8_t(reg)};
    return i2c_master_transmit_receive(touch,address,2,out,len,30)==ESP_OK;
}
static void release_touch() {
    // Keep the final position: releasing at (0,0) cancels a button tap by
    // moving outside its bounds before the phone sees the contact lift.
    uint8_t report[12]; memcpy(report,last_hid_report,sizeof(report));
    report[1]=report[7]=0;
    int64_t started=esp_timer_get_time();
    bool sent=airplay_control_port_send_hid_report(0x2a2a2a2a,report,sizeof(report),nullptr);
    if (sent) memcpy(last_hid_report,report,sizeof(report));
    ESP_LOGI("TOUCH","HID up sent=%d x=%u y=%u send_ms=%lld",sent,
        unsigned(report[2]|report[3]<<8),unsigned(report[4]|report[5]<<8),(esp_timer_get_time()-started)/1000);
}
static void poll(void *) {
    bool down=false,local=false,slider=false,consumed=false;
    menu_input::EdgeSwipe swipe;
    int x=0,y=0;
    uint8_t previous[12]={};
    uint8_t tracks[2]={255,255};
    int64_t last_update=esp_timer_get_time();
    while (true) {
        if (airplay_host_ui_take()) {
            if (down && !local) release_touch();
            local=true; consumed=true; swipe.active=false;
            display_menu(true);
            ESP_LOGI("TOUCH","OEM requestUI opened local menu");
        }
        uint8_t status=0;
        if (read_reg(0x814e,&status,1) && (status&0x80)) {
            unsigned count=status&15;
            uint8_t points[40]={};
            bool valid=count<=5 && (!count || read_reg(0x814f,points,count*8));
            uint8_t clear[]={0x81,0x4e,0};
            i2c_master_transmit(touch,clear,3,30);
            if (valid) {
                last_update=esp_timer_get_time();
                if (count) {
                    x=points[1]|points[2]<<8; y=points[3]|points[4]<<8;
                    if (!down) {
                        consumed=false;
                        slider=display_menu_visible() && menu_input::slider_hit(x,y);
                        local=display_menu_visible() || swipe.begin(x,y,count,last_update);
                        ESP_LOGI("TOUCH","down x=%d y=%d contacts=%u local=%d",x,y,count,local);
                    }
                    if (local && slider && !consumed) {
                        unsigned value=menu_input::slider_percent(x);
                        if (value!=display_get_brightness()) {
                            display_brightness(value); // PWM now; flash only on lift.
                            display_menu(true);
                        }
                    }
                    if (local && !display_menu_visible() && swipe.update(x,y,count,last_update)) {
                        consumed=true; display_menu(true);
                        ESP_LOGI("TOUCH","bottom swipe opened local menu");
                    }
                    if (!local && airplay_media_bridge_selected_screen()==110) {
                        uint8_t report[12]; memcpy(report,last_hid_report,sizeof(report)); report[1]=report[7]=0;
                        // Slot identity follows the controller track ID, rather than packet ordering.
                        for (unsigned slot=0;slot<2;++slot) {
                            bool found=false;
                            for (unsigned i=0;i<count;++i) if (points[i*8]==tracks[slot]) found=true;
                            if (!found) tracks[slot]=255;
                        }
                        for (unsigned i=0;i<count;++i) {
                            auto *p=points+i*8;
                            unsigned slot=2;
                            for (unsigned j=0;j<2;++j) if (tracks[j]==p[0]) slot=j;
                            if (slot==2) for (unsigned j=0;j<2;++j) if (tracks[j]==255) { slot=j; tracks[j]=p[0]; break; }
                            if (slot==2) continue;
                            unsigned o=slot*6;
                            unsigned px=p[1]|p[2]<<8, py=p[3]|p[4]<<8;
                            if (px>=800 || py>=480) continue;
                            auto *profile=carplay_video_profile_current();
                            unsigned sx=px*profile->width/800,sy=py*profile->height/480;
                            report[o]=slot; report[o+1]=1;
                            report[o+2]=sx; report[o+3]=sx>>8;
                            report[o+4]=sy; report[o+5]=sy>>8;
                        }
                        if (memcmp(report,previous,12)) {
                            int64_t sent_at=esp_timer_get_time();
                            bool sent=airplay_control_port_send_hid_report(0x2a2a2a2a,report,12,nullptr);
                            if (sent) { memcpy(previous,report,12); memcpy(last_hid_report,report,12); }
                            if (!down) ESP_LOGI("TOUCH","HID down sent=%d send_ms=%lld",sent,(esp_timer_get_time()-sent_at)/1000);
                        }
                    }
                } else if (down) {
                    if (slider) {
                        display_save_brightness();
                    } else if (local && !consumed && display_menu_visible()) {
                        if (y>=174 && y<254 && x>=30 && x<770) {
                            unsigned index=unsigned(x-30)/(740/carplay_video_profile_count());
                            if (index<carplay_video_profile_count() && index!=carplay_video_profile_index()) {
                                release_touch();
                                if (carplay_video_profile_select(index)==ESP_OK) {
                                    ESP_LOGI("TOUCH","profile selected=%s restarting",carplay_video_profile_at(index)->label);
                                    vTaskDelay(pdMS_TO_TICKS(100)); esp_restart();
                                }
                            }
                        } else if (y>=64 && y<128) {
                            airplay_media_bridge_select_screen(x<400?110:111);
                            display_menu(false);
                            airplay_control_port_set_display(x<400?110:111);
                            airplay_control_port_request_main_screen_keyframe();
                        } else if (y>=423) {
                            display_menu(false);
                            airplay_control_port_request_main_screen_keyframe();
                        }
                    } else if (!local) release_touch();
                    slider=false; swipe.active=false;
                    memset(previous,0,12); previous[6]=1;
                    tracks[0]=tracks[1]=255;
                    ESP_LOGI("TOUCH","up");
                }
                down=count!=0;
            }
        }
        if (down && esp_timer_get_time()-last_update>500000) {
            if (!local) release_touch();
            memset(previous,0,12); previous[6]=1; down=false; slider=false; swipe.active=false;
            tracks[0]=tracks[1]=255;
            ESP_LOGW("TOUCH","stale contacts released");
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
esp_err_t menu_start() {
    gpio_config_t irq={}; irq.pin_bit_mask=1ULL<<2; irq.mode=GPIO_MODE_INPUT; irq.pull_up_en=GPIO_PULLUP_ENABLE;
    gpio_config(&irq);
    i2c_master_bus_config_t config={};
    config.i2c_port=I2C_NUM_0; config.sda_io_num=GPIO_NUM_47; config.scl_io_num=GPIO_NUM_48;
    config.clk_source=I2C_CLK_SRC_DEFAULT; config.glitch_ignore_cnt=7; config.flags.enable_internal_pullup=true;
    i2c_master_bus_handle_t bus;
    esp_err_t err=i2c_new_master_bus(&config,&bus);
    if (err!=ESP_OK) return err;
    for (unsigned addr:{0x5dU,0x14U}) {
        if (i2c_master_probe(bus,addr,50)!=ESP_OK) continue;
        i2c_device_config_t device={}; device.dev_addr_length=I2C_ADDR_BIT_LEN_7;
        device.device_address=addr; device.scl_speed_hz=400000;
        err=i2c_master_bus_add_device(bus,&device,&touch);
        if (err!=ESP_OK) return err;
        uint8_t product[5]={}; read_reg(0x8140,product,4);
        ESP_LOGI("TOUCH","GT911 ready addr=0x%02x product=%.4s SDA=47 SCL=48",addr,product);
        return xTaskCreate(poll,"touch_menu",4096,nullptr,3,nullptr)==pdPASS?ESP_OK:ESP_ERR_NO_MEM;
    }
    ESP_LOGW("TOUCH","GT911 absent; menu remains visible");
    return ESP_ERR_NOT_FOUND;
}
