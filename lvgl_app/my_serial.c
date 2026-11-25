/* ==========================================
 * 串口助手页面 (my_serial.c)
 *
 * 结构：
 *   顶部：标题 / 状态行 / 页签（Terminal / Config / Modbus / Home）
 *   Terminal：日志 + HEX 收发 + 时间戳 + 可选校验码 + 定时自动发送 + 导出
 *   Config  ：波特率/数据位/校验位/停止位/流控
 *   Modbus  ：RTU / ASCII / TCP 报文组装与发送
 *
 * 线程模型：
 *   主线程（LVGL）  ：建界面、lv_timer_handler、100ms 定时器刷日志
 *   串口线程（pthread）：独占串口，只做 read() 和环形缓冲区写入，不调用 lv_*
 *   TCP 发送线程      ：每次发送临时起一个，收完数据同样塞进环形缓冲区
 * ========================================== */

#define _FILE_OFFSET_BITS 64

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <termios.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "lvgl/lvgl.h"
#include "my_serial.h"

/* ---------- 串口参数 ---------- */
#define UART_PATH         "/dev/ttyS2"
#define SERIAL_BUF_SIZE   4096
#define RX_DRAIN_PER_TICK 512
#define LOG_MAX_CHARS     8000
#define SERIAL_CFG_PATH   "/root/.lvgl_serial_cfg"

#define KEYBOARD_HEIGHT   190

/* ---------- 共享环形缓冲区 ---------- */
static int              g_serial_fd = -1;
static pthread_t        g_serial_thread;
static volatile int     g_serial_running = 0;

static pthread_mutex_t  g_serial_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t          g_serial_buf[SERIAL_BUF_SIZE];
static int              g_serial_wr = 0;
static int              g_serial_rd = 0;
static int              g_serial_cnt = 0;

static uint32_t         g_rx_total = 0;

/* ---------- 串口配置 ---------- */
typedef struct {
    int  baud;
    int  databits;   /* 5..8 */
    char parity;     /* 'N' / 'E' / 'O' */
    int  stopbits;   /* 1 / 2 */
    int  flow;       /* 0=NONE 1=RTS/CTS */
} serial_cfg_t;

static serial_cfg_t g_cfg = { 115200, 8, 'N', 1, 0 };

/* ---------- 显示开关 ---------- */
static int g_hex_rx = 0;
static int g_hex_tx = 0;
static int g_ts_on  = 0;

/* ---------- UI 控件 ---------- */
static lv_obj_t * g_status_lbl;
static lv_obj_t * g_log_ta;
static lv_obj_t * g_send_ta;
static lv_obj_t * g_keyboard;
static lv_obj_t * g_hex_sw;
static lv_obj_t * g_hextx_sw;
static lv_obj_t * g_ts_sw;
static lv_obj_t * g_auto_sw;
static lv_obj_t * g_auto_ta;
static lv_obj_t * g_cksum_dd;

static lv_obj_t * g_panel_term;
static lv_obj_t * g_panel_cfg;
static lv_obj_t * g_panel_mod;

static lv_obj_t * g_baud_dd;
static lv_obj_t * g_data_dd;
static lv_obj_t * g_parity_dd;
static lv_obj_t * g_stop_dd;
static lv_obj_t * g_flow_dd;

static lv_obj_t * g_mb_rtu_btn;
static lv_obj_t * g_mb_ascii_btn;
static lv_obj_t * g_mb_tcp_btn;
static lv_obj_t * g_mb_slave_ta;
static lv_obj_t * g_mb_func_dd;
static lv_obj_t * g_mb_addr_ta;
static lv_obj_t * g_mb_qty_ta;
static lv_obj_t * g_mb_host_ta;
static lv_obj_t * g_mb_port_ta;
static lv_obj_t * g_mb_preview_ta;

static lv_obj_t * g_tab_btns[3];

static int g_hex_col = 0;
static int g_line_start = 1;

/* Modbus 报文 */
static uint8_t g_mb_frame[320];
static int     g_mb_len = 0;
static int     g_mb_proto = 0;   /* 0=RTU 1=ASCII 2=TCP */
static uint16_t g_mb_txid = 0;

/* 定时自动发送 */
static lv_timer_t * g_auto_timer = NULL;
static uint8_t  g_auto_bytes[256];
static int      g_auto_len = 0;
static char     g_auto_shown[300];
static int      g_auto_on = 0;

/* ================= 前向声明 ================= */
static void refresh_status(void);
static void sync_config_ui(void);
static void set_panel(int idx);
static void hide_keyboard(void);

/* ================= 工具函数 ================= */
static void format_timestamp(char *out, size_t size)
{
    struct timespec ts;
    struct tm tm_now;
    clock_gettime(CLOCK_REALTIME, &ts);
    localtime_r(&ts.tv_sec, &tm_now);
    snprintf(out, size,
             "[%02d:%02d:%02d.%03d] ",
             tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec,
             (int)(ts.tv_nsec / 1000000));
}

/* 放宽的 HEX 解析：空格/逗号/分号/换行可有可无，0x 前缀可有可无，
 * 只要剩下的十六进制字符数是偶数就按字节解析。 */
static int parse_hex_string(const char *text, uint8_t *out, int max_len)
{
    char clean[1024];
    int  k = 0;

    for (const char *p = text; *p; ) {
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
            p += 2;
            continue;
        }
        if (*p == ' ' || *p == '\t' || *p == ',' || *p == ';' ||
            *p == '\n' || *p == '\r') {
            p++;
            continue;
        }
        if (!isxdigit((unsigned char)*p))
            return -1;

        if (k >= (int)sizeof(clean) - 1)
            return -1;
        clean[k++] = *p++;
    }

    if (k == 0 || (k & 1))
        return -1;

    int n = 0;
    for (int i = 0; i < k; i += 2) {
        char token[3] = { clean[i], clean[i + 1], 0 };
        char *end = NULL;
        long v = strtol(token, &end, 16);
        if (end == token)
            return -1;
        if (n >= max_len)
            break;
        out[n++] = (uint8_t)v;
    }
    return n;
}

static int hex_to_uint(const char *text, unsigned *out)
{
    char *end = NULL;
    unsigned long v = strtoul(text, &end, 16);
    if (end == text)
        return -1;
    while (*end == ' ' || *end == '\t')
        end++;
    if (*end != '\0')
        return -1;
    *out = (unsigned)v;
    return 0;
}

static uint16_t crc16_modbus(const uint8_t *data, int len)
{
    uint16_t crc = 0xFFFF;
    for (int i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            if (crc & 1)
                crc = (uint16_t)((crc >> 1) ^ 0xA001);
            else
                crc >>= 1;
        }
    }
    return crc;
}

static uint16_t crc16_ccitt(const uint8_t *data, int len)
{
    uint16_t crc = 0xFFFF;
    for (int i = 0; i < len; i++) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (int b = 0; b < 8; b++) {
            if (crc & 0x8000)
                crc = (uint16_t)((crc << 1) ^ 0x1021);
            else
                crc <<= 1;
        }
    }
    return crc;
}

static uint8_t lrc8(const uint8_t *data, int len)
{
    uint8_t sum = 0;
    for (int i = 0; i < len; i++)
        sum = (uint8_t)(sum + data[i]);
    return (uint8_t)(0x100 - sum);
}

static uint8_t sum8(const uint8_t *data, int len)
{
    uint8_t s = 0;
    for (int i = 0; i < len; i++)
        s = (uint8_t)(s + data[i]);
    return s;
}

static uint8_t xor8(const uint8_t *data, int len)
{
    uint8_t x = 0;
    for (int i = 0; i < len; i++)
        x ^= data[i];
    return x;
}

/* ================= 串口底层 ================= */
static speed_t baud_to_speed(int baud)
{
    switch (baud) {
    case 9600:   return B9600;
    case 19200:  return B19200;
    case 38400:  return B38400;
    case 57600:  return B57600;
    case 115200: return B115200;
    case 230400: return B230400;
    case 921600: return B921600;
    default:     return B115200;
    }
}

static int apply_termios(void)
{
    if (g_serial_fd < 0)
        return -1;

    struct termios tio;
    if (tcgetattr(g_serial_fd, &tio) != 0)
        return -1;

    cfmakeraw(&tio);
    tio.c_cflag |= (CLOCAL | CREAD);
    if (g_cfg.flow)
        tio.c_cflag |= CRTSCTS;
    else
        tio.c_cflag &= ~CRTSCTS;
    tio.c_cflag &= ~CSTOPB;
    tio.c_cflag &= ~PARENB;
    tio.c_cflag &= ~PARODD;
    tio.c_cflag &= ~CSIZE;

    switch (g_cfg.databits) {
    case 5:  tio.c_cflag |= CS5; break;
    case 6:  tio.c_cflag |= CS6; break;
    case 7:  tio.c_cflag |= CS7; break;
    default: tio.c_cflag |= CS8; break;
    }

    if (g_cfg.parity == 'E' || g_cfg.parity == 'O') {
        tio.c_cflag |= PARENB;
        if (g_cfg.parity == 'O')
            tio.c_cflag |= PARODD;
    }

    if (g_cfg.stopbits == 2)
        tio.c_cflag |= CSTOPB;

    tio.c_cc[VMIN]  = 0;
    tio.c_cc[VTIME] = 0;

    cfsetispeed(&tio, baud_to_speed(g_cfg.baud));
    cfsetospeed(&tio, baud_to_speed(g_cfg.baud));

    return tcsetattr(g_serial_fd, TCSANOW, &tio) == 0 ? 0 : -1;
}

static void load_cfg(void)
{
    FILE *fp = fopen(SERIAL_CFG_PATH, "r");
    if (!fp)
        return;

    char parity = 'N';
    int baud = 115200, data = 8, stop = 1, flow = 0;
    if (fscanf(fp, "%d %d %c %d %d", &baud, &data, &parity, &stop, &flow) >= 4) {
        if (baud > 0 && data >= 5 && data <= 8 &&
            (parity == 'N' || parity == 'E' || parity == 'O') &&
            (stop == 1 || stop == 2)) {
            g_cfg.baud = baud;
            g_cfg.databits = data;
            g_cfg.parity = parity;
            g_cfg.stopbits = stop;
            g_cfg.flow = (flow == 1) ? 1 : 0;
        }
    }
    fclose(fp);
}

static void save_cfg(void)
{
    FILE *fp = fopen(SERIAL_CFG_PATH, "w");
    if (!fp)
        return;
    fprintf(fp, "%d %d %c %d %d\n", g_cfg.baud, g_cfg.databits,
            g_cfg.parity, g_cfg.stopbits, g_cfg.flow);
    fclose(fp);
}

static void serial_push_rx(const uint8_t *data, int len)
{
    pthread_mutex_lock(&g_serial_lock);
    for (int i = 0; i < len; i++) {
        g_serial_buf[g_serial_wr] = data[i];
        g_serial_wr = (g_serial_wr + 1) % SERIAL_BUF_SIZE;
        if (g_serial_cnt < SERIAL_BUF_SIZE)
            g_serial_cnt++;
        else
            g_serial_rd = (g_serial_rd + 1) % SERIAL_BUF_SIZE;
    }
    pthread_mutex_unlock(&g_serial_lock);
}

static void serial_push_text(const char *text)
{
    serial_push_rx((const uint8_t *)text, (int)strlen(text));
}

/* ================= 串口接收线程 ================= */
static void * serial_thread_fn(void * arg)
{
    (void)arg;
    uint8_t tmp[256];

    while (g_serial_running) {
        ssize_t n = read(g_serial_fd, tmp, sizeof(tmp));

        if (n > 0)
            serial_push_rx(tmp, (int)n);
        else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            fprintf(stderr, "serial read error: %s\n", strerror(errno));
            break;
        }

        usleep(2000);
    }

    return NULL;
}

/* ================= 日志 ================= */
static void log_append(const char * text)
{
    if (!g_log_ta || !text)
        return;

    const char * cur = lv_textarea_get_text(g_log_ta);
    if (cur && strlen(cur) > LOG_MAX_CHARS) {
        static char tail[LOG_MAX_CHARS / 2 + 1];
        size_t len = strlen(cur);
        memcpy(tail, cur + len - (LOG_MAX_CHARS / 2), LOG_MAX_CHARS / 2);
        tail[LOG_MAX_CHARS / 2] = '\0';
        lv_textarea_set_text(g_log_ta, tail);
    }

    lv_textarea_add_text(g_log_ta, text);
    lv_textarea_set_cursor_pos(g_log_ta, LV_TEXTAREA_CURSOR_LAST);
}

static void refresh_status(void)
{
    if (!g_status_lbl)
        return;

    char buf[96];
    snprintf(buf, sizeof(buf), "%s  %d %d%c%d   RX %u B",
             UART_PATH, g_cfg.baud, g_cfg.databits, g_cfg.parity,
             g_cfg.stopbits, g_rx_total);
    lv_label_set_text(g_status_lbl, buf);
}

static void format_rx(const char * raw, int n, char * out, size_t out_size)
{
    size_t m = 0;
    char ts[32];

    for (int i = 0; i < n && m + 16 < out_size; i++) {
        unsigned char c = (unsigned char)raw[i];

        if (g_ts_on && g_line_start) {
            format_timestamp(ts, sizeof(ts));
            int len = snprintf(out + m, out_size - m, "%s", ts);
            if (len < 0 || (size_t)len >= out_size - m) {
                m = out_size - 1;
                break;
            }
            m += (size_t)len;
        }

        if (g_hex_rx) {
            int len = snprintf(out + m, out_size - m, "%02X ", c);
            if (len < 0 || (size_t)len >= out_size - m) {
                m = out_size - 1;
                break;
            }
            m += (size_t)len;
            g_hex_col++;
            if (g_hex_col >= 16) {
                if (m + 2 < out_size)
                    out[m++] = '\n';
                g_hex_col = 0;
                g_line_start = 1;
            } else {
                g_line_start = 0;
            }
        } else {
            char ch;
            if (c == '\r')
                continue;
            else if (c == '\n' || c == '\t')
                ch = (char)c;
            else if (c >= 0x20 && c < 0x7F)
                ch = (char)c;
            else
                ch = '.';

            if (m + 2 < out_size)
                out[m++] = ch;

            g_line_start = (ch == '\n');
        }
    }

    out[m] = '\0';
}

static void serial_log_timer_cb(lv_timer_t * timer)
{
    (void)timer;

    char raw[RX_DRAIN_PER_TICK + 1];
    int  n = 0;

    pthread_mutex_lock(&g_serial_lock);
    while (g_serial_cnt > 0 && n < RX_DRAIN_PER_TICK) {
        raw[n++] = (char)g_serial_buf[g_serial_rd];
        g_serial_rd = (g_serial_rd + 1) % SERIAL_BUF_SIZE;
        g_serial_cnt--;
    }
    pthread_mutex_unlock(&g_serial_lock);

    if (n <= 0)
        return;

    char out[RX_DRAIN_PER_TICK * 4 + 64];
    format_rx(raw, n, out, sizeof(out));

    g_rx_total += (uint32_t)n;

    if (out[0])
        log_append(out);

    refresh_status();
}

/* ================= 发送 ================= */
static void send_bytes(const uint8_t * data, int len, const char * shown)
{
    if (g_serial_fd >= 0 && len > 0)
        write(g_serial_fd, data, (size_t)len);

    char line[400];
    snprintf(line, sizeof(line), ">> %s\n", shown ? shown : "");
    log_append(line);
}

static void hide_keyboard(void)
{
    if (g_keyboard)
        lv_obj_add_flag(g_keyboard, LV_OBJ_FLAG_HIDDEN);
}

static void send_btn_cb(lv_event_t * e)
{
    (void)e;

    const char * txt = lv_textarea_get_text(g_send_ta);
    if (!txt || !*txt)
        return;

    if (g_hex_tx) {
        uint8_t bytes[256];
        int n = parse_hex_string(txt, bytes, sizeof(bytes));
        if (n <= 0) {
            log_append("!! invalid HEX input\n");
            return;
        }
        char shown[800];
        int m = 0;
        for (int i = 0; i < n && m < (int)sizeof(shown) - 4; i++)
            m += snprintf(shown + m, sizeof(shown) - m, "%02X ", bytes[i]);
        send_bytes(bytes, n, shown);
    } else {
        char line[600];
        snprintf(line, sizeof(line), "%s\r\n", txt);
        send_bytes((const uint8_t *)line, (int)strlen(line), txt);
    }

    lv_textarea_set_text(g_send_ta, "");
    hide_keyboard();
}

/* 按选择的校验种类，把校验值追加到输入框 */
static void crc_btn_cb(lv_event_t * e)
{
    (void)e;

    const char * txt = lv_textarea_get_text(g_send_ta);
    if (!txt || !*txt) {
        log_append("!! input empty for checksum\n");
        return;
    }

    uint8_t bytes[256];
    int n = parse_hex_string(txt, bytes, sizeof(bytes));
    if (n <= 0) {
        /* 不是 HEX 就按文本字节算 */
        n = (int)strlen(txt);
        if (n > (int)sizeof(bytes))
            n = (int)sizeof(bytes);
        memcpy(bytes, txt, (size_t)n);
    }

    int type = lv_dropdown_get_selected(g_cksum_dd);
    uint8_t app[4];
    int m = 0;
    char suffix[64];

    if (type == 0) {                     /* Modbus CRC16, 低字节在前 */
        uint16_t c = crc16_modbus(bytes, n);
        app[m++] = c & 0xFF;
        app[m++] = (uint8_t)(c >> 8);
    } else if (type == 1) {              /* CRC16-CCITT, 高字节在前 */
        uint16_t c = crc16_ccitt(bytes, n);
        app[m++] = (uint8_t)(c >> 8);
        app[m++] = c & 0xFF;
    } else if (type == 2) {              /* SUM8 */
        app[m++] = sum8(bytes, n);
    } else if (type == 3) {              /* XOR8 */
        app[m++] = xor8(bytes, n);
    } else {                             /* LRC */
        app[m++] = lrc8(bytes, n);
    }

    int k = 0;
    for (int i = 0; i < m; i++)
        k += snprintf(suffix + k, sizeof(suffix) - k, " %02X", app[i]);

    char buf[600];
    snprintf(buf, sizeof(buf), "%s%s", txt, suffix);
    lv_textarea_set_text(g_send_ta, buf);
}

static void clear_btn_cb(lv_event_t * e)
{
    (void)e;
    if (g_log_ta)
        lv_textarea_set_text(g_log_ta, "");
    g_rx_total = 0;
    g_hex_col = 0;
    g_line_start = 1;
    refresh_status();
}

static void export_btn_cb(lv_event_t * e)
{
    (void)e;

    if (!g_log_ta)
        return;

    char path[96];
    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    snprintf(path, sizeof(path), "/root/serial_log_%04d%02d%02d_%02d%02d%02d.txt",
             tm_now.tm_year + 1900, tm_now.tm_mon + 1, tm_now.tm_mday,
             tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);

    FILE *fp = fopen(path, "w");
    if (!fp) {
        log_append("!! export failed\n");
        return;
    }
    const char * txt = lv_textarea_get_text(g_log_ta);
    fwrite(txt, 1, strlen(txt), fp);
    fclose(fp);

    char line[160];
    snprintf(line, sizeof(line), "*** saved: %s\n", path);
    log_append(line);
}

/* ================= 定时自动发送 ================= */
static void auto_send_tick_cb(lv_timer_t * timer)
{
    (void)timer;
    if (g_auto_len > 0)
        send_bytes(g_auto_bytes, g_auto_len, g_auto_shown);
}

static void update_auto_period(void)
{
    if (!g_auto_timer)
        return;

    int ms = atoi(lv_textarea_get_text(g_auto_ta));
    if (ms < 50)
        ms = 50;
    if (ms > 600000)
        ms = 600000;
    lv_timer_set_period(g_auto_timer, (uint32_t)ms);
}

static void auto_sw_cb(lv_event_t * e)
{
    (void)e;

    g_auto_on = lv_obj_has_state(g_auto_sw, LV_STATE_CHECKED) ? 1 : 0;

    if (!g_auto_on) {
        if (g_auto_timer)
            lv_timer_pause(g_auto_timer);
        log_append("*** auto send OFF\n");
        return;
    }

    /* 取当前输入框作为自动发送内容 */
    const char * txt = lv_textarea_get_text(g_send_ta);
    if (!txt || !*txt) {
        log_append("!! auto send: input empty\n");
        lv_obj_clear_state(g_auto_sw, LV_STATE_CHECKED);
        g_auto_on = 0;
        return;
    }

    g_auto_len = 0;
    if (g_hex_tx) {
        uint8_t bytes[256];
        int n = parse_hex_string(txt, bytes, sizeof(bytes));
        if (n <= 0) {
            log_append("!! auto send: invalid HEX\n");
            lv_obj_clear_state(g_auto_sw, LV_STATE_CHECKED);
            g_auto_on = 0;
            return;
        }
        memcpy(g_auto_bytes, bytes, (size_t)n);
        g_auto_len = n;
        int m = 0;
        for (int i = 0; i < n && m < (int)sizeof(g_auto_shown) - 4; i++)
            m += snprintf(g_auto_shown + m, sizeof(g_auto_shown) - m, "%02X ", bytes[i]);
    } else {
        int m = 0;
        const char * p = txt;
        while (*p && m < (int)sizeof(g_auto_bytes) - 2) {
            g_auto_bytes[m++] = (uint8_t)*p++;
            g_auto_shown[m - 1] = (char)g_auto_bytes[m - 1];
        }
        g_auto_bytes[m++] = '\r';
        g_auto_bytes[m++] = '\n';
        g_auto_shown[m - 2] = '\0';
        g_auto_len = m;
    }

    if (!g_auto_timer) {
        g_auto_timer = lv_timer_create(auto_send_tick_cb, 1000, NULL);
        lv_timer_set_repeat_count(g_auto_timer, -1);
    }
    update_auto_period();
    lv_timer_resume(g_auto_timer);
    log_append("*** auto send ON\n");
}

static void auto_ta_changed_cb(lv_event_t * e)
{
    (void)e;
    if (g_auto_on)
        update_auto_period();
}

/* ================= 键盘 ================= */
static void keyboard_event_cb(lv_event_t * e)
{
    if (e->code == LV_EVENT_READY || e->code == LV_EVENT_CANCEL)
        hide_keyboard();
}

static void ta_clicked_cb(lv_event_t * e)
{
    lv_obj_t * ta = lv_event_get_target(e);
    if (!g_keyboard)
        return;
    lv_keyboard_set_textarea(g_keyboard, ta);
    lv_obj_clear_flag(g_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_keyboard);
}

static void outside_click_cb(lv_event_t * e)
{
    if (!g_keyboard || lv_obj_has_flag(g_keyboard, LV_OBJ_FLAG_HIDDEN))
        return;

    lv_obj_t * t = lv_event_get_target(e);

    /* 落在键盘或输入框上的点击不关闭键盘 */
    for (lv_obj_t * o = t; o; o = lv_obj_get_parent(o)) {
        if (o == g_keyboard)
            return;
        if (lv_obj_check_type(o, &lv_textarea_class))
            return;
    }

    hide_keyboard();
}

static void enable_bubble(lv_obj_t * obj)
{
    uint32_t n = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t * child = lv_obj_get_child(obj, (int32_t)i);
        if (child == g_keyboard)
            continue;
        lv_obj_add_flag(child, LV_OBJ_FLAG_EVENT_BUBBLE);
        enable_bubble(child);
    }
}

/* ================= 页签 ================= */
static void home_btn_cb(lv_event_t * e)
{
    serial_back_cb_t cb = (serial_back_cb_t)lv_event_get_user_data(e);
    hide_keyboard();
    if (cb)
        cb();
}

static void set_panel(int idx)
{
    lv_obj_add_flag(g_panel_term, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_panel_cfg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_panel_mod, LV_OBJ_FLAG_HIDDEN);

    if (idx == 0)
        lv_obj_clear_flag(g_panel_term, LV_OBJ_FLAG_HIDDEN);
    else if (idx == 1)
        lv_obj_clear_flag(g_panel_cfg, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_clear_flag(g_panel_mod, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < 3; i++) {
        if (i == idx)
            lv_obj_add_state(g_tab_btns[i], LV_STATE_CHECKED);
        else
            lv_obj_clear_state(g_tab_btns[i], LV_STATE_CHECKED);
    }

    hide_keyboard();
}

static void tab_clicked_cb(lv_event_t * e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    set_panel(idx);
}

static void toggle_hex_cb(lv_event_t * e)
{
    g_hex_rx = lv_obj_has_state(g_hex_sw, LV_STATE_CHECKED) ? 1 : 0;
    g_hex_col = 0;
    g_line_start = 1;
}

static void toggle_hextx_cb(lv_event_t * e)
{
    g_hex_tx = lv_obj_has_state(g_hextx_sw, LV_STATE_CHECKED) ? 1 : 0;
}

static void toggle_ts_cb(lv_event_t * e)
{
    g_ts_on = lv_obj_has_state(g_ts_sw, LV_STATE_CHECKED) ? 1 : 0;
}

/* ================= Config ================= */
static void apply_cfg_cb(lv_event_t * e)
{
    (void)e;

    static const int bauds[] = { 9600, 19200, 38400, 57600, 115200, 230400, 921600 };
    static const int datas[] = { 5, 6, 7, 8 };
    static const char pars[] = { 'N', 'E', 'O' };
    static const int stops[] = { 1, 2 };

    int b = lv_dropdown_get_selected(g_baud_dd);
    int d = lv_dropdown_get_selected(g_data_dd);
    int p = lv_dropdown_get_selected(g_parity_dd);
    int s = lv_dropdown_get_selected(g_stop_dd);
    int f = lv_dropdown_get_selected(g_flow_dd);

    if (b >= 0 && b < 7) g_cfg.baud = bauds[b];
    if (d >= 0 && d < 4) g_cfg.databits = datas[d];
    if (p >= 0 && p < 3) g_cfg.parity = pars[p];
    if (s >= 0 && s < 2) g_cfg.stopbits = stops[s];
    if (f >= 0) g_cfg.flow = (f == 1) ? 1 : 0;

    if (apply_termios() == 0) {
        save_cfg();
        sync_config_ui();
        refresh_status();
        log_append("*** serial config applied\n");
    } else {
        log_append("!! apply config failed\n");
    }
}

static void sync_config_ui(void)
{
    static const int bauds[] = { 9600, 19200, 38400, 57600, 115200, 230400, 921600 };

    if (!g_baud_dd)
        return;

    for (int i = 0; i < 7; i++)
        if (bauds[i] == g_cfg.baud)
            lv_dropdown_set_selected(g_baud_dd, i);

    lv_dropdown_set_selected(g_data_dd, g_cfg.databits - 5);
    lv_dropdown_set_selected(g_parity_dd,
                             g_cfg.parity == 'N' ? 0 : (g_cfg.parity == 'E' ? 1 : 2));
    lv_dropdown_set_selected(g_stop_dd, g_cfg.stopbits == 2 ? 1 : 0);
    if (g_flow_dd)
        lv_dropdown_set_selected(g_flow_dd, g_cfg.flow ? 1 : 0);
}

/* ================= Modbus ================= */
static void mb_select_proto(int mode)
{
    g_mb_proto = mode;

    if (mode == 0) {
        lv_obj_add_state(g_mb_rtu_btn, LV_STATE_CHECKED);
        lv_obj_clear_state(g_mb_ascii_btn, LV_STATE_CHECKED);
        lv_obj_clear_state(g_mb_tcp_btn, LV_STATE_CHECKED);
    } else if (mode == 1) {
        lv_obj_clear_state(g_mb_rtu_btn, LV_STATE_CHECKED);
        lv_obj_add_state(g_mb_ascii_btn, LV_STATE_CHECKED);
        lv_obj_clear_state(g_mb_tcp_btn, LV_STATE_CHECKED);
    } else {
        lv_obj_clear_state(g_mb_rtu_btn, LV_STATE_CHECKED);
        lv_obj_clear_state(g_mb_ascii_btn, LV_STATE_CHECKED);
        lv_obj_add_state(g_mb_tcp_btn, LV_STATE_CHECKED);
    }
}

static void mb_proto_cb(lv_event_t * e)
{
    int mode = (int)(intptr_t)lv_event_get_user_data(e);
    mb_select_proto(mode);
}

static int mb_build(void)
{
    static const uint8_t funcs[] = { 0x01, 0x03, 0x05, 0x06, 0x10 };
    int fi = lv_dropdown_get_selected(g_mb_func_dd);
    if (fi < 0 || fi > 4)
        return -1;

    unsigned id = 0, addr = 0, qty = 0;

    if (hex_to_uint(lv_textarea_get_text(g_mb_slave_ta), &id) != 0 || id > 0xFF)
        return -1;
    if (hex_to_uint(lv_textarea_get_text(g_mb_addr_ta), &addr) != 0 || addr > 0xFFFF)
        return -1;
    {
        const char * qs = lv_textarea_get_text(g_mb_qty_ta);
        char *end = NULL;
        qty = (unsigned)strtoul(qs, &end, 10);
        if (end == qs || *end != '\0' || qty > 0xFFFF)
            return -1;
    }

    uint8_t pdu[64];
    int pn = 0;
    pdu[pn++] = funcs[fi];
    pdu[pn++] = (uint8_t)(addr >> 8);
    pdu[pn++] = (uint8_t)(addr & 0xFF);
    pdu[pn++] = (uint8_t)(qty >> 8);
    pdu[pn++] = (uint8_t)(qty & 0xFF);

    if (g_mb_proto == 2) {                 /* Modbus TCP: MBAP + PDU */
        g_mb_txid++;
        int m = 0;
        g_mb_frame[m++] = (uint8_t)(g_mb_txid >> 8);
        g_mb_frame[m++] = (uint8_t)(g_mb_txid & 0xFF);
        g_mb_frame[m++] = 0x00;
        g_mb_frame[m++] = 0x00;
        uint16_t len = (uint16_t)(pn + 1);
        g_mb_frame[m++] = (uint8_t)(len >> 8);
        g_mb_frame[m++] = (uint8_t)(len & 0xFF);
        g_mb_frame[m++] = (uint8_t)id;
        memcpy(g_mb_frame + m, pdu, (size_t)pn);
        m += pn;
        g_mb_len = m;
    } else {
        uint8_t payload[80];
        payload[0] = (uint8_t)id;
        memcpy(payload + 1, pdu, (size_t)pn);
        int plen = pn + 1;

        if (g_mb_proto == 1) {             /* ASCII */
            char *out = (char *)g_mb_frame;
            int m = 0;
            out[m++] = ':';
            for (int i = 0; i < plen; i++)
                m += snprintf(out + m, sizeof(g_mb_frame) - m, "%02X", payload[i]);
            uint8_t lrc = lrc8(payload, plen);
            m += snprintf(out + m, sizeof(g_mb_frame) - m, "%02X", lrc);
            out[m++] = '\r';
            out[m++] = '\n';
            g_mb_len = m;
        } else {                           /* RTU */
            memcpy(g_mb_frame, payload, (size_t)plen);
            uint16_t crc = crc16_modbus(payload, plen);
            g_mb_frame[plen] = (uint8_t)(crc & 0xFF);
            g_mb_frame[plen + 1] = (uint8_t)(crc >> 8);
            g_mb_len = plen + 2;
        }
    }

    return 0;
}

static void mb_preview_show(void)
{
    char text[700];
    int m = 0;

    for (int i = 0; i < g_mb_len && m < (int)sizeof(text) - 4; i++)
        m += snprintf(text + m, sizeof(text) - m, "%02X ", g_mb_frame[i]);
    text[m] = '\0';

    lv_textarea_set_text(g_mb_preview_ta, text);
}

static void mb_generate_cb(lv_event_t * e)
{
    (void)e;

    if (mb_build() != 0) {
        log_append("!! modbus: bad field\n");
        return;
    }
    mb_preview_show();
}

/* Modbus TCP 发送线程 */
typedef struct {
    char host[64];
    int  port;
    int  len;
    uint8_t data[320];
} tcp_job_t;

static void * tcp_send_thread(void * arg)
{
    tcp_job_t * job = (tcp_job_t *)arg;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        serial_push_text("!! tcp socket failed\n");
        free(job);
        return NULL;
    }

    struct timeval tv;
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)job->port);

    if (inet_pton(AF_INET, job->host, &sa.sin_addr) != 1) {
        serial_push_text("!! tcp bad host\n");
        close(fd);
        free(job);
        return NULL;
    }

    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        serial_push_text("!! tcp connect failed\n");
        close(fd);
        free(job);
        return NULL;
    }

    ssize_t w = write(fd, job->data, (size_t)job->len);
    (void)w;

    for (int i = 0; i < 3; i++) {
        uint8_t buf[256];
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n > 0)
            serial_push_rx(buf, (int)n);
        else
            break;
    }

    close(fd);
    free(job);
    return NULL;
}

static void mb_send_cb(lv_event_t * e)
{
    (void)e;

    if (mb_build() != 0) {
        log_append("!! modbus: bad field\n");
        return;
    }

    char shown[800];
    int m = 0;
    for (int i = 0; i < g_mb_len && m < (int)sizeof(shown) - 4; i++)
        m += snprintf(shown + m, sizeof(shown) - m, "%02X ", g_mb_frame[i]);
    shown[m] = '\0';

    if (g_mb_proto == 2) {
        const char * hs = lv_textarea_get_text(g_mb_host_ta);
        const char * ps = lv_textarea_get_text(g_mb_port_ta);
        if (!hs || !*hs || !ps || !*ps) {
            log_append("!! modbus tcp: bad host/port\n");
            return;
        }

        tcp_job_t * job = calloc(1, sizeof(tcp_job_t));
        if (!job) {
            log_append("!! modbus tcp: no memory\n");
            return;
        }
        strncpy(job->host, hs, sizeof(job->host) - 1);
        {
            char *end = NULL;
            unsigned long pv = strtoul(ps, &end, 10);
            if (end == ps || *end != '\0' || pv == 0 || pv > 65535) {
                log_append("!! modbus tcp: bad port\n");
                free(job);
                return;
            }
            job->port = (int)pv;
        }
        job->len = g_mb_len;
        memcpy(job->data, g_mb_frame, (size_t)g_mb_len);

        pthread_t th;
        if (pthread_create(&th, NULL, tcp_send_thread, job) != 0) {
            log_append("!! modbus tcp: thread failed\n");
            free(job);
            return;
        }
        pthread_detach(th);
    } else {
        if (g_serial_fd >= 0)
            write(g_serial_fd, g_mb_frame, (size_t)g_mb_len);
    }

    {
        char line[900];
        snprintf(line, sizeof(line), ">> %s\n", shown);
        log_append(line);
    }

    set_panel(0);   /* 发完回终端看结果 */
}

/* ================= UI 构建 ================= */
static lv_obj_t * make_tab(lv_obj_t * parent, const char * text, int x, int idx)
{
    lv_obj_t * btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 104, 34);
    lv_obj_align(btn, LV_ALIGN_TOP_LEFT, x, 8);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CHECKABLE);
    lv_obj_add_event_cb(btn, tab_clicked_cb, LV_EVENT_CLICKED, (void *)(intptr_t)idx);

    lv_obj_t * lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(lbl);
    return btn;
}

static lv_obj_t * make_label(lv_obj_t * parent, const char * text, int x, int y)
{
    lv_obj_t * lbl = lv_label_create(parent);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
    lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, x, y);
    return lbl;
}

static lv_obj_t * make_ta(lv_obj_t * parent, int x, int y, int w, const char * text,
                          const char * accepted)
{
    lv_obj_t * ta = lv_textarea_create(parent);
    lv_obj_set_size(ta, w, 40);
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, x, y);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_text(ta, text);
    if (accepted)
        lv_textarea_set_accepted_chars(ta, accepted);
    lv_obj_add_event_cb(ta, ta_clicked_cb, LV_EVENT_CLICKED, NULL);
    return ta;
}

static void build_terminal_panel(lv_obj_t * scr)
{
    g_panel_term = lv_obj_create(scr);
    lv_obj_set_size(g_panel_term, 1024, 550);
    lv_obj_align(g_panel_term, LV_ALIGN_TOP_LEFT, 0, 50);
    lv_obj_set_style_bg_opa(g_panel_term, 0, 0);
    lv_obj_set_style_border_width(g_panel_term, 0, 0);
    lv_obj_set_style_pad_all(g_panel_term, 0, 0);
    lv_obj_set_style_radius(g_panel_term, 0, 0);
    lv_obj_clear_flag(g_panel_term, LV_OBJ_FLAG_SCROLLABLE);

    g_log_ta = lv_textarea_create(g_panel_term);
    lv_obj_set_size(g_log_ta, 984, 250);
    lv_obj_align(g_log_ta, LV_ALIGN_TOP_LEFT, 20, 6);
    lv_obj_set_style_text_font(g_log_ta, &lv_font_montserrat_16, 0);
    lv_textarea_set_placeholder_text(g_log_ta, "received data ...");

    g_hex_sw = lv_switch_create(g_panel_term);
    lv_obj_align(g_hex_sw, LV_ALIGN_TOP_LEFT, 20, 266);
    lv_obj_add_event_cb(g_hex_sw, toggle_hex_cb, LV_EVENT_VALUE_CHANGED, NULL);
    make_label(g_panel_term, "HEX RX", 86, 272);

    g_hextx_sw = lv_switch_create(g_panel_term);
    lv_obj_align(g_hextx_sw, LV_ALIGN_TOP_LEFT, 160, 266);
    lv_obj_add_event_cb(g_hextx_sw, toggle_hextx_cb, LV_EVENT_VALUE_CHANGED, NULL);
    make_label(g_panel_term, "HEX TX", 226, 272);

    g_ts_sw = lv_switch_create(g_panel_term);
    lv_obj_align(g_ts_sw, LV_ALIGN_TOP_LEFT, 305, 266);
    lv_obj_add_event_cb(g_ts_sw, toggle_ts_cb, LV_EVENT_VALUE_CHANGED, NULL);
    make_label(g_panel_term, "Time", 371, 272);

    g_auto_sw = lv_switch_create(g_panel_term);
    lv_obj_align(g_auto_sw, LV_ALIGN_TOP_LEFT, 440, 266);
    lv_obj_add_event_cb(g_auto_sw, auto_sw_cb, LV_EVENT_VALUE_CHANGED, NULL);
    make_label(g_panel_term, "Auto", 506, 272);

    g_auto_ta = lv_textarea_create(g_panel_term);
    lv_obj_set_size(g_auto_ta, 90, 40);
    lv_obj_align(g_auto_ta, LV_ALIGN_TOP_LEFT, 580, 262);
    lv_textarea_set_one_line(g_auto_ta, true);
    lv_textarea_set_text(g_auto_ta, "1000");
    lv_textarea_set_accepted_chars(g_auto_ta, "0123456789");
    lv_obj_add_event_cb(g_auto_ta, ta_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(g_auto_ta, auto_ta_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t * export_btn = lv_btn_create(g_panel_term);
    lv_obj_set_size(export_btn, 120, 42);
    lv_obj_align(export_btn, LV_ALIGN_TOP_LEFT, 690, 262);
    lv_obj_add_event_cb(export_btn, export_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * ex_lbl = lv_label_create(export_btn);
    lv_label_set_text(ex_lbl, "Export");
    lv_obj_center(ex_lbl);

    lv_obj_t * clear_btn = lv_btn_create(g_panel_term);
    lv_obj_set_size(clear_btn, 120, 42);
    lv_obj_align(clear_btn, LV_ALIGN_TOP_LEFT, 825, 262);
    lv_obj_add_event_cb(clear_btn, clear_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * cl_lbl = lv_label_create(clear_btn);
    lv_label_set_text(cl_lbl, "Clear");
    lv_obj_center(cl_lbl);

    g_send_ta = lv_textarea_create(g_panel_term);
    lv_obj_set_size(g_send_ta, 520, 48);
    lv_obj_align(g_send_ta, LV_ALIGN_TOP_LEFT, 20, 308);
    lv_textarea_set_one_line(g_send_ta, true);
    lv_textarea_set_placeholder_text(g_send_ta, "text here, or HEX: AABBCC / AA BB CC");
    lv_obj_add_event_cb(g_send_ta, ta_clicked_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t * send_btn = lv_btn_create(g_panel_term);
    lv_obj_set_size(send_btn, 110, 48);
    lv_obj_align(send_btn, LV_ALIGN_TOP_LEFT, 550, 308);
    lv_obj_add_event_cb(send_btn, send_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * sd_lbl = lv_label_create(send_btn);
    lv_label_set_text(sd_lbl, "Send");
    lv_obj_center(sd_lbl);

    lv_obj_t * crc_btn = lv_btn_create(g_panel_term);
    lv_obj_set_size(crc_btn, 110, 48);
    lv_obj_align(crc_btn, LV_ALIGN_TOP_LEFT, 670, 308);
    lv_obj_add_event_cb(crc_btn, crc_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * crc_lbl = lv_label_create(crc_btn);
    lv_label_set_text(crc_lbl, "CRC");
    lv_obj_center(crc_lbl);

    g_cksum_dd = lv_dropdown_create(g_panel_term);
    lv_dropdown_set_options(g_cksum_dd,
        "CRC16-Modbus\nCRC16-CCITT\nSUM8\nXOR8\nLRC8");
    lv_obj_set_size(g_cksum_dd, 200, 48);
    lv_obj_align(g_cksum_dd, LV_ALIGN_TOP_LEFT, 790, 308);

    /* 键盘：默认隐藏 */
    g_keyboard = lv_keyboard_create(scr);
    lv_obj_set_size(g_keyboard, LV_PCT(100), KEYBOARD_HEIGHT);
    lv_obj_align(g_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(g_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(g_keyboard, keyboard_event_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(g_keyboard, keyboard_event_cb, LV_EVENT_CANCEL, NULL);
}

static void build_config_panel(lv_obj_t * scr)
{
    g_panel_cfg = lv_obj_create(scr);
    lv_obj_set_size(g_panel_cfg, 1024, 550);
    lv_obj_align(g_panel_cfg, LV_ALIGN_TOP_LEFT, 0, 50);
    lv_obj_set_style_bg_opa(g_panel_cfg, 0, 0);
    lv_obj_set_style_border_width(g_panel_cfg, 0, 0);
    lv_obj_set_style_pad_all(g_panel_cfg, 0, 0);
    lv_obj_set_style_radius(g_panel_cfg, 0, 0);
    lv_obj_clear_flag(g_panel_cfg, LV_OBJ_FLAG_SCROLLABLE);

    make_label(g_panel_cfg, "Baud rate:", 40, 20);
    g_baud_dd = lv_dropdown_create(g_panel_cfg);
    lv_dropdown_set_options(g_baud_dd, "9600\n19200\n38400\n57600\n115200\n230400\n921600");
    lv_obj_set_size(g_baud_dd, 220, 44);
    lv_obj_align(g_baud_dd, LV_ALIGN_TOP_LEFT, 300, 14);

    make_label(g_panel_cfg, "Data bits:", 40, 80);
    g_data_dd = lv_dropdown_create(g_panel_cfg);
    lv_dropdown_set_options(g_data_dd, "5\n6\n7\n8");
    lv_obj_set_size(g_data_dd, 220, 44);
    lv_obj_align(g_data_dd, LV_ALIGN_TOP_LEFT, 300, 74);

    make_label(g_panel_cfg, "Parity:", 40, 140);
    g_parity_dd = lv_dropdown_create(g_panel_cfg);
    lv_dropdown_set_options(g_parity_dd, "None\nEven\nOdd");
    lv_obj_set_size(g_parity_dd, 220, 44);
    lv_obj_align(g_parity_dd, LV_ALIGN_TOP_LEFT, 300, 134);

    make_label(g_panel_cfg, "Stop bits:", 40, 200);
    g_stop_dd = lv_dropdown_create(g_panel_cfg);
    lv_dropdown_set_options(g_stop_dd, "1\n2");
    lv_obj_set_size(g_stop_dd, 220, 44);
    lv_obj_align(g_stop_dd, LV_ALIGN_TOP_LEFT, 300, 194);

    make_label(g_panel_cfg, "Flow control:", 40, 260);
    g_flow_dd = lv_dropdown_create(g_panel_cfg);
    lv_dropdown_set_options(g_flow_dd, "None\nRTS/CTS");
    lv_obj_set_size(g_flow_dd, 220, 44);
    lv_obj_align(g_flow_dd, LV_ALIGN_TOP_LEFT, 300, 254);

    lv_obj_t * apply_btn = lv_btn_create(g_panel_cfg);
    lv_obj_set_size(apply_btn, 200, 60);
    lv_obj_align(apply_btn, LV_ALIGN_TOP_LEFT, 40, 320);
    lv_obj_add_event_cb(apply_btn, apply_cfg_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * a_lbl = lv_label_create(apply_btn);
    lv_label_set_text(a_lbl, "Apply");
    lv_obj_center(a_lbl);

    sync_config_ui();
}

static void build_modbus_panel(lv_obj_t * scr)
{
    g_panel_mod = lv_obj_create(scr);
    lv_obj_set_size(g_panel_mod, 1024, 550);
    lv_obj_align(g_panel_mod, LV_ALIGN_TOP_LEFT, 0, 50);
    lv_obj_set_style_bg_opa(g_panel_mod, 0, 0);
    lv_obj_set_style_border_width(g_panel_mod, 0, 0);
    lv_obj_set_style_pad_all(g_panel_mod, 0, 0);
    lv_obj_set_style_radius(g_panel_mod, 0, 0);
    lv_obj_clear_flag(g_panel_mod, LV_OBJ_FLAG_SCROLLABLE);

    make_label(g_panel_mod, "Protocol:", 40, 16);
    g_mb_rtu_btn = lv_btn_create(g_panel_mod);
    lv_obj_set_size(g_mb_rtu_btn, 100, 40);
    lv_obj_align(g_mb_rtu_btn, LV_ALIGN_TOP_LEFT, 170, 10);
    lv_obj_add_flag(g_mb_rtu_btn, LV_OBJ_FLAG_CHECKABLE);
    lv_obj_add_event_cb(g_mb_rtu_btn, mb_proto_cb, LV_EVENT_CLICKED, (void *)(intptr_t)0);
    lv_obj_t * rtu_lbl = lv_label_create(g_mb_rtu_btn);
    lv_label_set_text(rtu_lbl, "RTU");
    lv_obj_center(rtu_lbl);

    g_mb_ascii_btn = lv_btn_create(g_panel_mod);
    lv_obj_set_size(g_mb_ascii_btn, 100, 40);
    lv_obj_align(g_mb_ascii_btn, LV_ALIGN_TOP_LEFT, 280, 10);
    lv_obj_add_flag(g_mb_ascii_btn, LV_OBJ_FLAG_CHECKABLE);
    lv_obj_add_event_cb(g_mb_ascii_btn, mb_proto_cb, LV_EVENT_CLICKED, (void *)(intptr_t)1);
    lv_obj_t * asc_lbl = lv_label_create(g_mb_ascii_btn);
    lv_label_set_text(asc_lbl, "ASCII");
    lv_obj_center(asc_lbl);

    g_mb_tcp_btn = lv_btn_create(g_panel_mod);
    lv_obj_set_size(g_mb_tcp_btn, 100, 40);
    lv_obj_align(g_mb_tcp_btn, LV_ALIGN_TOP_LEFT, 390, 10);
    lv_obj_add_flag(g_mb_tcp_btn, LV_OBJ_FLAG_CHECKABLE);
    lv_obj_add_event_cb(g_mb_tcp_btn, mb_proto_cb, LV_EVENT_CLICKED, (void *)(intptr_t)2);
    lv_obj_t * tcp_lbl = lv_label_create(g_mb_tcp_btn);
    lv_label_set_text(tcp_lbl, "TCP");
    lv_obj_center(tcp_lbl);

    make_label(g_panel_mod, "Slave ID:", 40, 70);
    g_mb_slave_ta = make_ta(g_panel_mod, 170, 64, 100, "01", "0123456789ABCDEFabcdef");

    make_label(g_panel_mod, "Function:", 300, 70);
    g_mb_func_dd = lv_dropdown_create(g_panel_mod);
    lv_dropdown_set_options(g_mb_func_dd,
        "01 read coils\n03 read holding\n05 write coil\n06 write register\n10 write multiple");
    lv_obj_set_size(g_mb_func_dd, 340, 40);
    lv_obj_align(g_mb_func_dd, LV_ALIGN_TOP_LEFT, 420, 64);
    lv_dropdown_set_selected(g_mb_func_dd, 1);

    make_label(g_panel_mod, "Address:", 40, 120);
    g_mb_addr_ta = make_ta(g_panel_mod, 170, 114, 120, "0000", "0123456789ABCDEFabcdef");

    make_label(g_panel_mod, "Quantity:", 320, 120);
    g_mb_qty_ta = make_ta(g_panel_mod, 440, 114, 120, "1", "0123456789");

    make_label(g_panel_mod, "TCP host:", 40, 170);
    g_mb_host_ta = make_ta(g_panel_mod, 170, 164, 240, "192.168.1.1", "0123456789.");

    make_label(g_panel_mod, "Port:", 440, 170);
    g_mb_port_ta = make_ta(g_panel_mod, 520, 164, 100, "502", "0123456789");

    lv_obj_t * gen_btn = lv_btn_create(g_panel_mod);
    lv_obj_set_size(gen_btn, 160, 46);
    lv_obj_align(gen_btn, LV_ALIGN_TOP_LEFT, 40, 215);
    lv_obj_add_event_cb(gen_btn, mb_generate_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * g_lbl = lv_label_create(gen_btn);
    lv_label_set_text(g_lbl, "Generate");
    lv_obj_center(g_lbl);

    lv_obj_t * msend_btn = lv_btn_create(g_panel_mod);
    lv_obj_set_size(msend_btn, 160, 46);
    lv_obj_align(msend_btn, LV_ALIGN_TOP_LEFT, 220, 215);
    lv_obj_add_event_cb(msend_btn, mb_send_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * m_lbl = lv_label_create(msend_btn);
    lv_label_set_text(m_lbl, "Send");
    lv_obj_center(m_lbl);

    make_label(g_panel_mod, "Frame:", 40, 275);
    g_mb_preview_ta = lv_textarea_create(g_panel_mod);
    lv_obj_set_size(g_mb_preview_ta, 984, 90);
    lv_obj_align(g_mb_preview_ta, LV_ALIGN_TOP_LEFT, 20, 300);
    lv_textarea_set_placeholder_text(g_mb_preview_ta, "generated frame ...");

    mb_select_proto(0);
}

/* ================= 对外接口 ================= */
void create_serial_screen(lv_obj_t * parent_scr, serial_back_cb_t back_cb)
{
    lv_obj_t * scr = parent_scr;
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x101820), 0);

    lv_obj_t * title = lv_label_create(scr);
    lv_label_set_text(title, "Serial Monitor");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x00FFCC), 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 20, 6);

    g_status_lbl = lv_label_create(scr);
    lv_label_set_text(g_status_lbl, UART_PATH "  115200 8N1  RX 0 B");
    lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(0x88AACC), 0);
    lv_obj_align(g_status_lbl, LV_ALIGN_TOP_LEFT, 20, 36);

    g_tab_btns[0] = make_tab(scr, "Terminal", 560, 0);
    g_tab_btns[1] = make_tab(scr, "Config", 670, 1);
    g_tab_btns[2] = make_tab(scr, "Modbus", 780, 2);

    lv_obj_t * home_btn = lv_btn_create(scr);
    lv_obj_set_size(home_btn, 104, 34);
    lv_obj_align(home_btn, LV_ALIGN_TOP_LEFT, 890, 8);
    lv_obj_add_event_cb(home_btn, home_btn_cb, LV_EVENT_CLICKED, (void *)back_cb);
    lv_obj_t * home_lbl = lv_label_create(home_btn);
    lv_label_set_text(home_lbl, "Home");
    lv_obj_set_style_text_font(home_lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(home_lbl);

    build_terminal_panel(scr);
    build_config_panel(scr);
    build_modbus_panel(scr);

    set_panel(0);

    /* 点键盘外任意位置关闭键盘 */
    enable_bubble(scr);
    lv_obj_add_flag(scr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(scr, outside_click_cb, LV_EVENT_CLICKED, NULL);

    lv_timer_create(serial_log_timer_cb, 100, NULL);
}

void serial_select_panel(int idx)
{
    set_panel(idx);
}

int init_serial_hardware(void)
{
    if (g_serial_running)
        return 0;

    load_cfg();

    int fd = open(UART_PATH, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        fprintf(stderr, "open %s failed: %s\n", UART_PATH, strerror(errno));
        return -1;
    }

    g_serial_fd = fd;

    if (apply_termios() != 0) {
        fprintf(stderr, "configure %s failed: %s\n", UART_PATH, strerror(errno));
        close(fd);
        g_serial_fd = -1;
        return -1;
    }

    tcflush(fd, TCIOFLUSH);

    g_serial_running = 1;
    if (pthread_create(&g_serial_thread, NULL, serial_thread_fn, NULL) != 0) {
        g_serial_running = 0;
        close(fd);
        g_serial_fd = -1;
        return -1;
    }

    sync_config_ui();
    refresh_status();
    printf("serial assistant started: %s\n", UART_PATH);
    return 0;
}

void deinit_serial_hardware(void)
{
    if (!g_serial_running)
        return;

    g_serial_running = 0;
    pthread_join(g_serial_thread, NULL);

    if (g_serial_fd >= 0) {
        close(g_serial_fd);
        g_serial_fd = -1;
    }
}
