#include "menu.h"
#include "menu_input.h"
#include "display.h"
#include "board_config.h"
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
static void write_reg(uint16_t reg,uint8_t value) {
    uint8_t data[]={uint8_t(reg>>8),uint8_t(reg),value};
    i2c_master_transmit(touch,data,3,30);
}
// GT1151Q 原始坐标是竖屏 320x480，显示按 480x320 横屏扫描。
// 方向常量集中在 board_config.h，实测不对只改那三个 bool。
static void map_touch(int rx,int ry,int &x,int &y) {
    if (board::touch_swap_xy) { x=ry; y=rx; } else { x=rx; y=ry; }
    if (board::touch_invert_x) x=board::width-1-x;
    if (board::touch_invert_y) y=board::height-1-y;
    if (x<0) x=0;
    if (x>=board::width) x=board::width-1;
    if (y<0) y=0;
    if (y>=board::height) y=board::height-1;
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
        bool ok=read_reg(0x814e,&status,1);
        if (!ok) {
            static unsigned fails=0;
            if ((fails++%50)==0) ESP_LOGW("TOUCH","status read failed (%u)",fails);
        } else if (status&0x80) {
            unsigned count=status&15;
            // GT1151Q: 每个触点 8 字节，x/y 在 0..3，track id 在 p[7]
            uint8_t points[40]={};
            bool valid=count<=5 && (!count || read_reg(0x8150,points,count*8));
            write_reg(0x814e,0x00);   // 必须无条件清，否则不再上报
            if (valid) {
                last_update=esp_timer_get_time();
                if (count) {
                    int rx=points[0]|points[1]<<8;
                    int ry=points[2]|points[3]<<8;
                    map_touch(rx,ry,x,y);
                    if (!down) {
                        consumed=false;
                        slider=display_menu_visible() && menu_input::slider_hit(x,y);
                        local=display_menu_visible() || swipe.begin(x,y,count,last_update);
                        ESP_LOGI("TOUCH","down raw=%d,%d -> %d,%d contacts=%u local=%d",rx,ry,x,y,count,local);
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
                            for (unsigned i=0;i<count;++i) if (points[i*8+7]==tracks[slot]) found=true;
                            if (!found) tracks[slot]=255;
                        }
                        for (unsigned i=0;i<count;++i) {
                            auto *p=points+i*8;
                            unsigned slot=2;
                            for (unsigned j=0;j<2;++j) if (tracks[j]==p[7]) slot=j;
                            if (slot==2) for (unsigned j=0;j<2;++j) if (tracks[j]==255) { slot=j; tracks[j]=p[7]; break; }
                            if (slot==2) continue;
                            unsigned o=slot*6;
                            int px=p[0]|p[1]<<8, py=p[2]|p[3]<<8;
                            if (px>=board::width || py>=board::height) continue;
                            auto *profile=carplay_video_profile_current();
                            unsigned sx=px*profile->width/board::width,sy=py*profile->height/board::height;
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
                        // 480x320 版菜单的命中区（与 display_menu 的布局对应）
                        if (y>=126 && y<182 && x>=18 && x<462) {
                            unsigned index=unsigned(x-18)/113;
                            if (index<carplay_video_profile_count() && index!=carplay_video_profile_index()) {
                                release_touch();
                                if (carplay_video_profile_select(index)==ESP_OK) {
                                    ESP_LOGI("TOUCH","profile selected=%s restarting",carplay_video_profile_at(index)->label);
                                    vTaskDelay(pdMS_TO_TICKS(100)); esp_restart();
                                }
                            }
                        } else if (y>=42 && y<90) {
                            airplay_media_bridge_select_screen(x<235?110:111);
                            display_menu(false);
                            airplay_control_port_set_display(x<235?110:111);
                            airplay_control_port_request_main_screen_keyframe();
                        } else if (y>=258) {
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
        } else {
            static unsigned idle=0;
            if ((idle++%250)==0) ESP_LOGI("TOUCH","status=0x%02x idle (%u)",status,idle);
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
    // GT1151Q：INT 上拉决定 I2C 地址（上拉=0x14），RST 走 IO47
    gpio_config_t irq={}; irq.pin_bit_mask=1ULL<<board::touch_irq; irq.mode=GPIO_MODE_INPUT;
    irq.pull_up_en=GPIO_PULLUP_ENABLE;
    gpio_config(&irq);
    gpio_config_t rst={}; rst.pin_bit_mask=1ULL<<board::touch_rst; rst.mode=GPIO_MODE_OUTPUT;
    gpio_config(&rst);
    gpio_set_level((gpio_num_t)board::touch_rst,1); vTaskDelay(pdMS_TO_TICKS(5));
    gpio_set_level((gpio_num_t)board::touch_rst,0); vTaskDelay(pdMS_TO_TICKS(15));
    gpio_set_level((gpio_num_t)board::touch_rst,1); vTaskDelay(pdMS_TO_TICKS(120));

    i2c_master_bus_config_t config={};
    config.i2c_port=I2C_NUM_0; config.sda_io_num=(gpio_num_t)board::touch_sda; config.scl_io_num=(gpio_num_t)board::touch_scl;
    config.clk_source=I2C_CLK_SRC_DEFAULT; config.glitch_ignore_cnt=7; config.flags.enable_internal_pullup=true;
    i2c_master_bus_handle_t bus;
    esp_err_t err=i2c_new_master_bus(&config,&bus);
    if (err!=ESP_OK) return err;
    for (unsigned addr:{0x14U,0x5dU}) {
        if (i2c_master_probe(bus,addr,50)!=ESP_OK) continue;
        i2c_device_config_t device={}; device.dev_addr_length=I2C_ADDR_BIT_LEN_7;
        device.device_address=addr; device.scl_speed_hz=100000;
        err=i2c_master_bus_add_device(bus,&device,&touch);
        if (err!=ESP_OK) return err;
        uint8_t product[4]={};
        if (!read_reg(0x8140,product,4)) { touch=nullptr; continue; }
        bool printable=true;
        for (int i=0;i<4;++i) if (product[i]<0x20||product[i]>0x7e) printable=false;
        if (!printable) { ESP_LOGW("TOUCH","addr 0x%02x no product id",addr); touch=nullptr; continue; }
        write_reg(0x814e,0x00);
        write_reg(0x8040,0x00);   // Command: Normal（复位后显式进入正常模式）
        ESP_LOGI("TOUCH","GT1151Q ready addr=0x%02x product=%.4s SDA=%d SCL=%d RST=%d",addr,product,
                 board::touch_sda,board::touch_scl,board::touch_rst);
        return xTaskCreate(poll,"touch_menu",4096,nullptr,3,nullptr)==pdPASS?ESP_OK:ESP_ERR_NO_MEM;
    }
    ESP_LOGW("TOUCH","GT1151Q absent; menu remains visible");
    return ESP_ERR_NOT_FOUND;
}
