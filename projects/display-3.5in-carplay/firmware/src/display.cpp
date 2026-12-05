#include "display.h"
#include "board_config.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include <string.h>
#include "esp_lcd_panel_rgb.h"
#include "esp_lcd_panel_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "menu_font.h"
#include <stdio.h>
#include <atomic>
#include "carplay_video_profile.h"

static esp_lcd_panel_handle_t panel;
static uint16_t *buffers[2];
static SemaphoreHandle_t released;
static unsigned front;
static bool pending;
static SemaphoreHandle_t draw_lock;
static std::atomic<bool> menu_visible{true};
static unsigned brightness=80;
static unsigned saved_brightness=80;
struct DrawGuard {
    DrawGuard() { xSemaphoreTake(draw_lock,portMAX_DELAY); }
    ~DrawGuard() { xSemaphoreGive(draw_lock); }
};
static bool wait_buffer() {
    if (pending && !xSemaphoreTake(released,pdMS_TO_TICKS(500))) return false;
    pending=false; return true;
}
static void submit(uint16_t *dst) {
    if (esp_lcd_panel_draw_bitmap(panel,0,0,board::width,board::height,dst)==ESP_OK) {
        while (xSemaphoreTake(released,0)) {} front^=1; pending=true;
    }
}
static void box(uint16_t *fb,int x,int y,int w,int h,uint16_t color) {
    for (int row=y;row<y+h;++row) for (int col=x;col<x+w;++col) fb[row*board::width+col]=color;
}
static void text(uint16_t *fb,int x,int y,const char *s,uint16_t color=0xffff) {
    while (*s) {
        uint32_t c=uint8_t(*s++);
        if (c>=0xe0) { c=(c&15)<<12; c|=(uint8_t(*s++)&63)<<6; c|=uint8_t(*s++)&63; }
        int advance=c<128?12:22;
        for (auto &glyph:menu_glyphs) if (glyph.code==c) {
            for (int yy=0;yy<32;++yy) for (int xx=0;xx<32;++xx)
                if ((glyph.rows[yy]>>xx)&1 && x+xx>=0 && x+xx<board::width && y+yy>=0 && y+yy<board::height)
                    fb[(y+yy)*board::width+x+xx]=color;
            advance=glyph.advance;
            break;
        }
        x+=advance;
    }
}
static void centered_text(uint16_t *fb,int x,int y,int width,const char *label,uint16_t color=0xffff) {
    int measured=0;
    const char *s=label;
    while (*s) {
        uint32_t c=uint8_t(*s++);
        if (c>=0xe0) { c=(c&15)<<12; c|=(uint8_t(*s++)&63)<<6; c|=uint8_t(*s++)&63; }
        for (auto &glyph:menu_glyphs) if (glyph.code==c) { measured+=glyph.advance; break; }
    }
    text(fb,x+(width-measured)/2,y,label,color);
}
bool display_menu_visible() { return menu_visible.load(); }
unsigned display_get_brightness() { return brightness; }
void display_brightness(unsigned percent) {
    brightness=percent<10?10:(percent>100?100:percent);
    ledc_set_duty(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_0,2047*brightness/100);
    ledc_update_duty(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_0);
}
esp_err_t display_save_brightness() {
    if (brightness==saved_brightness) return ESP_OK;
    nvs_handle_t n;
    esp_err_t result=nvs_open("screen_ui",NVS_READWRITE,&n);
    if (result==ESP_OK) {
        result=nvs_set_u8(n,"brightness",brightness);
        if (result==ESP_OK) result=nvs_commit(n);
        nvs_close(n);
    }
    if (result==ESP_OK) saved_brightness=brightness;
    ESP_LOGI("DISPLAY","brightness saved=%u%% result=%s",brightness,esp_err_to_name(result));
    return result;
}
void display_menu(bool visible) {
    DrawGuard guard;
    menu_visible=visible;
    if (!wait_buffer()) return;
    auto *fb=buffers[front^1];
    for (int i=0;i<board::width*board::height;++i) fb[i]=0x0843;
    if (!visible) {
        centered_text(fb,0,220,800,"等待连接");
        centered_text(fb,0,421,800,"底部中间上滑打开菜单",0x9cf3);
        submit(fb); return;
    }
    text(fb,30,16,"CarPlay S3 设置");
    box(fb,30,64,355,64,0x11cb); centered_text(fb,30,80,355,"主界面");
    box(fb,415,64,355,64,0x11cb); centered_text(fb,415,80,355,"副屏地图");
    text(fb,30,138,"分辨率预设 / 切换会重启",0x9cf3);
    const char *descriptions[]={"流畅","流畅","均衡","清晰"};
    unsigned count=carplay_video_profile_count(),slot=740/count;
    for (unsigned i=0;i<count;++i) {
        int x=30+i*slot;
        box(fb,x,174,slot-12,80,i==carplay_video_profile_index()?0x05b5:0x2948);
        centered_text(fb,x,180,slot-12,carplay_video_profile_at(i)->label);
        centered_text(fb,x,214,slot-12,descriptions[i]);
    }
    char label[64]; snprintf(label,sizeof(label),"亮度 %u%%",brightness); text(fb,30,275,label);
    text(fb,620,275,"松手保存",0x9cf3);
    unsigned thumb=50+(brightness-10)*700/90;
    box(fb,50,333,700,12,0x2948); box(fb,50,333,thumb-50,12,0x05d7);
    box(fb,thumb-9,321,18,36,0xffff);
    text(fb,30,380,"音频 / 未接功放",0x9cf3);
    box(fb,30,423,740,45,0x032d); centered_text(fb,30,429,740,"返回 CarPlay");
    submit(fb);
}
uint32_t display_frame_crc() {
    return panel?esp_rom_crc32_le(0,reinterpret_cast<const uint8_t *>(buffers[front]),board::width*board::height*2):0;
}
static esp_err_t backlight_init() {
    ledc_timer_config_t timer={};
    timer.speed_mode=LEDC_LOW_SPEED_MODE; timer.timer_num=LEDC_TIMER_0;
    timer.duty_resolution=LEDC_TIMER_11_BIT;
    timer.freq_hz=board::backlight_frequency_hz; timer.clk_cfg=LEDC_AUTO_CLK;
    esp_err_t err=ledc_timer_config(&timer);
    if (err!=ESP_OK) return err;
    ledc_channel_config_t channel={};
    channel.gpio_num=board::backlight; channel.speed_mode=LEDC_LOW_SPEED_MODE;
    channel.channel=LEDC_CHANNEL_0; channel.timer_sel=LEDC_TIMER_0;
    channel.intr_type=LEDC_INTR_DISABLE;
    channel.duty=(1U<<board::backlight_resolution_bits)-1;
    err=ledc_channel_config(&channel);
    if (err==ESP_OK) ESP_LOGI("DISPLAY","BACKLIGHT_READY GPIO=%d PWM=%uHz bits=%u active=high brightness=100%%",
        board::backlight,board::backlight_frequency_hz,board::backlight_resolution_bits);
    return err;
}
static bool IRAM_ATTR complete(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *) {
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR(released, &wake);
    return wake == pdTRUE;
}

esp_err_t display_init() {
    draw_lock=xSemaphoreCreateMutex();
    if (!draw_lock) return ESP_ERR_NO_MEM;
    released = xSemaphoreCreateBinary();
    if (!released) return ESP_ERR_NO_MEM;
    esp_lcd_rgb_panel_config_t c = {};
    c.clk_src = LCD_CLK_SRC_DEFAULT;
    c.timings.pclk_hz = board::pixel_clock_hz;
    c.timings.h_res = board::width; c.timings.v_res = board::height;
    c.timings.hsync_pulse_width = 48; c.timings.hsync_back_porch = 40; c.timings.hsync_front_porch = 8;
    c.timings.vsync_pulse_width = 2; c.timings.vsync_back_porch = 40; c.timings.vsync_front_porch = 6;
    c.timings.flags.pclk_active_neg = true;
    c.data_width = 16; c.bits_per_pixel = 16; c.num_fbs = 2;
    c.bounce_buffer_size_px = board::width * 20;
    c.dma_burst_size = 64;
    c.hsync_gpio_num = board::hsync; c.vsync_gpio_num = board::vsync;
    c.pclk_gpio_num = board::pclk; c.de_gpio_num = board::de; c.disp_gpio_num = -1;
    memcpy(c.data_gpio_nums, board::rgb_pins, sizeof(board::rgb_pins));
    c.flags.fb_in_psram = true;
    esp_err_t err = esp_lcd_new_rgb_panel(&c, &panel);
    if (err != ESP_OK) return err;
    void *fb0=nullptr, *fb1=nullptr;
    err = esp_lcd_rgb_panel_get_frame_buffer(panel, 2, &fb0, &fb1);
    if (err != ESP_OK) return err;
    buffers[0]=static_cast<uint16_t *>(fb0); buffers[1]=static_cast<uint16_t *>(fb1);
    for (auto *fb : buffers) {
        // Diagnostic color bars; these are not a CarPlay screen.
        const uint16_t colors[] = {0xffff,0xffe0,0x07ff,0x07e0,0xf81f,0xf800,0x001f,0};
        for (int y = 0; y < board::height; ++y)
            for (int x = 0; x < board::width; ++x) fb[y*board::width+x] = colors[x/100];
    }
    esp_lcd_rgb_panel_event_callbacks_t cb = {};
    cb.on_frame_buf_complete = complete;
    err = esp_lcd_rgb_panel_register_event_callbacks(panel, &cb, nullptr);
    if (err != ESP_OK) return err;
    err = esp_lcd_panel_reset(panel);
    if (err==ESP_OK) err=esp_lcd_panel_init(panel);
    if (err!=ESP_OK) return err;
    err=backlight_init();
    if (err!=ESP_OK) return err;
    nvs_handle_t n; uint8_t saved=80;
    if (nvs_open("screen_ui",NVS_READONLY,&n)==ESP_OK) { nvs_get_u8(n,"brightness",&saved); nvs_close(n); }
    display_brightness(saved); saved_brightness=brightness;
    ESP_LOGI("DISPLAY","brightness restored=%u%%",brightness);
    display_menu(true);
    return ESP_OK;
}

static inline int clip(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

esp_err_t display_i420(const uint8_t *data, size_t size, int w, int h) {
    if (!panel || !data || w <= 0 || h <= 0 || w > 800 || h > 480 || (w&1) || (h&1) || size < size_t(w*h*3/2))
        return ESP_ERR_INVALID_ARG;
    const uint8_t *planes[]={data,data+w*h,data+w*h+w*h/4};
    const int strides[]={w,w/2,w/2};
    return display_i420_planes(planes,strides,w,h);
}

esp_err_t display_i420_planes(const uint8_t *const planes[3],const int strides[3],int w,int h) {
    if (!panel || !planes || !strides || w<=0 || h<=0 || w>800 || h>480 || (w&1) || (h&1) ||
        !planes[0] || !planes[1] || !planes[2] || strides[0]<w || strides[1]<w/2 || strides[2]<w/2)
        return ESP_ERR_INVALID_ARG;
    DrawGuard guard;
    if (menu_visible) return ESP_OK;
    if (pending) {
        if (!xSemaphoreTake(released, pdMS_TO_TICKS(500))) return ESP_ERR_TIMEOUT;
        pending = false;
    }
    auto *dst = buffers[front ^ 1];
    // Aspect-preserving integer coordinate map (no per-pixel integer division).
    int dw = board::width, dh = h * dw / w;
    if (dh > board::height) { dh = board::height; dw = w * dh / h; }
    const int ox = (board::width-dw)/2, oy = (board::height-dh)/2;
    uint16_t xmap[board::width];
    uint16_t source_row[800];
    for (int x = 0; x < dw; ++x) xmap[x] = x*w/dw;
    if (dw!=board::width || dh!=board::height) memset(dst, 0, board::width*board::height*2);
    const auto *data=planes[0], *u=planes[1], *v=planes[2];
    int previous_sy=-1;
    for (int y = 0; y < dh; ++y) {
        const int sy = y*h/dh;
        auto *row = dst + (y+oy)*board::width+ox;
        if (sy==previous_sy) { memcpy(row,row-board::width,dw*2); continue; }
        previous_sy=sy;
        for (int sx = 0; sx < w; sx+=2) {
            int uu=int(u[(sy/2)*strides[1]+sx/2])-128,vv=int(v[(sy/2)*strides[2]+sx/2])-128;
            int red=409*vv+128,green=-100*uu-208*vv+128,blue=516*uu+128;
            for (int pair=0;pair<2;++pair) {
                int yy=298*(int(data[sy*strides[0]+sx+pair])-16);
                int r=clip((yy+red)>>8),g=clip((yy+green)>>8),b=clip((yy+blue)>>8);
                source_row[sx+pair]=uint16_t(((r>>3)<<11)|((g>>2)<<5)|(b>>3));
            }
        }
        if (dw==w) memcpy(row,source_row,w*2);
        else for (int x=0;x<dw;++x) row[x]=source_row[xmap[x]];
    }
    esp_err_t err = esp_lcd_panel_draw_bitmap(panel, 0, 0, board::width, board::height, dst);
    // Drain after submission: a callback between an earlier drain and submission
    // would refer to the old buffer and permit writing it while still scanning.
    if (err == ESP_OK) { while (xSemaphoreTake(released, 0)) {} front ^= 1; pending = true; }
    return err;
}
