/*
 * flash_stealth_pro.c
 *
 * Native macOS USB HID Firmware Flasher & Stock-Restore Tool for:
 *   Turtle Beach Stealth Pro Xbox Headset (HaloXRx)
 *     - Application VID:PID = 0x10F5 : 0x2197 (UsagePage 0xFF00, Usage 0x01)
 *     - Bootloader  VID:PID = 0x10F5 : 0x219B (Microchip PIC32 AN1388 USB HID)
 *
 * Build:
 *   clang -Wall -Wextra -O2 -framework CoreFoundation -framework IOKit \
 *         -o flash_stealth_pro flash_stealth_pro.c
 */

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDLib.h>
#include <ctype.h>
#include <libgen.h>
#include <mach-o/dyld.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TB_VID                  0x10F5
#define PID_HALO_X_RX_APP       0x2197  /* Stealth Pro Xbox Headset (App) */
#define PID_HALO_X_RX_BL        0x219B  /* Stealth Pro Xbox Headset (PIC32 Bootloader) */
#define PID_HALO_P_RX_APP       0x2196  /* Stealth Pro PlayStation Headset (App) */
#define PID_HALO_P_TX_APP       0x2198  /* Stealth Pro PlayStation Transmitter */
#define PID_HALO_X_TX_APP       0x2199  /* Stealth Pro Xbox Transmitter */

#define HID_PACKET_SIZE         64
#define MAX_HEX_RECORDS         32768

typedef struct {
    uint8_t  len;
    uint16_t addr;
    uint8_t  type;
    uint8_t  data[32];
    uint8_t  checksum;
    uint8_t  raw_len;
    uint8_t  raw[40]; /* [len, addr_hi, addr_lo, type, data..., checksum] */
} HexRecord;

typedef struct {
    HexRecord *records;
    size_t     count;
    uint32_t   min_addr;
    uint32_t   max_addr;
    size_t     total_data_bytes;
} HexImage;

typedef struct {
    uint8_t rx_buf[HID_PACKET_SIZE];
    CFIndex rx_len;
    bool    got_report;
    uint8_t report_buf[256];
} HidSession;

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hex_byte(const char *p) {
    int hi = hex_nibble(p[0]);
    int lo = hex_nibble(p[1]);
    if (hi < 0 || lo < 0) return -1;
    return (hi << 4) | lo;
}

static bool load_and_verify_ihex(const char *path, HexImage *out) {
    memset(out, 0, sizeof(*out));
    out->min_addr = 0xFFFFFFFFu;
    out->max_addr = 0;

    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "[ERROR] Cannot open HEX file: %s\n", path);
        return false;
    }

    HexRecord *recs = calloc(MAX_HEX_RECORDS, sizeof(HexRecord));
    if (!recs) {
        fclose(f);
        return false;
    }

    char line[512];
    size_t line_no = 0;
    size_t count = 0;
    uint32_t upper = 0;
    bool saw_eof = false;

    while (fgets(line, sizeof(line), f)) {
        line_no++;
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p == '\0') continue;
        if (*p != ':') {
            fprintf(stderr, "[ERROR] Line %zu does not start with ':'\n", line_no);
            free(recs);
            fclose(f);
            return false;
        }
        p++;
        size_t slen = strlen(p);
        while (slen > 0 && isspace((unsigned char)p[slen - 1])) {
            p[--slen] = '\0';
        }
        if (slen < 10 || (slen % 2) != 0) {
            fprintf(stderr, "[ERROR] Malformed Intel HEX record at line %zu\n", line_no);
            free(recs);
            fclose(f);
            return false;
        }
        size_t nbytes = slen / 2;
        if (nbytes > sizeof(recs[0].raw)) {
            fprintf(stderr, "[ERROR] Record too long (%zu B) at line %zu\n", nbytes, line_no);
            free(recs);
            fclose(f);
            return false;
        }
        if (count >= MAX_HEX_RECORDS) {
            fprintf(stderr, "[ERROR] Too many HEX records (> %d)\n", MAX_HEX_RECORDS);
            free(recs);
            fclose(f);
            return false;
        }

        HexRecord *r = &recs[count];
        uint8_t sum = 0;
        for (size_t i = 0; i < nbytes; i++) {
            int b = hex_byte(p + i * 2);
            if (b < 0) {
                fprintf(stderr, "[ERROR] Invalid hex digit at line %zu\n", line_no);
                free(recs);
                fclose(f);
                return false;
            }
            r->raw[i] = (uint8_t)b;
            sum = (uint8_t)(sum + (uint8_t)b);
        }
        if (sum != 0) {
            fprintf(stderr, "[ERROR] Checksum mismatch at line %zu (sum=0x%02X)\n", line_no, sum);
            free(recs);
            fclose(f);
            return false;
        }

        r->raw_len = (uint8_t)nbytes;
        r->len = r->raw[0];
        r->addr = ((uint16_t)r->raw[1] << 8) | r->raw[2];
        r->type = r->raw[3];
        if ((size_t)r->len + 5 != nbytes || r->len > sizeof(r->data)) {
            fprintf(stderr, "[ERROR] Record length mismatch at line %zu\n", line_no);
            free(recs);
            fclose(f);
            return false;
        }
        if (r->len > 0) {
            memcpy(r->data, &r->raw[4], r->len);
        }
        r->checksum = r->raw[4 + r->len];

        if (r->type == 0x04 && r->len == 2) {
            upper = ((uint32_t)r->data[0] << 8) | r->data[1];
        } else if (r->type == 0x00 && r->len > 0) {
            uint32_t full = (upper << 16) + r->addr;
            if (full < out->min_addr) out->min_addr = full;
            if (full + r->len - 1 > out->max_addr) out->max_addr = full + r->len - 1;
            out->total_data_bytes += r->len;
        } else if (r->type == 0x01) {
            saw_eof = true;
        }

        count++;
    }
    fclose(f);

    if (!saw_eof || count == 0) {
        fprintf(stderr, "[ERROR] HEX file missing EOF (:00000001FF) record\n");
        free(recs);
        return false;
    }
    if (out->min_addr != 0x1D007F00u || out->max_addr > 0x1D03FFFFu) {
        fprintf(stderr,
                "[ERROR] Unexpected PIC32 physical address range 0x%08X..0x%08X "
                "(expected 0x1D007F00..0x1D03D39F)\n",
                out->min_addr, out->max_addr);
        free(recs);
        return false;
    }

    out->records = recs;
    out->count = count;
    return true;
}

static int get_int_prop(IOHIDDeviceRef dev, CFStringRef key) {
    CFTypeRef ref = IOHIDDeviceGetProperty(dev, key);
    if (!ref || CFGetTypeID(ref) != CFNumberGetTypeID()) return -1;
    int val = -1;
    CFNumberGetValue((CFNumberRef)ref, kCFNumberIntType, &val);
    return val;
}

static void get_str_prop(IOHIDDeviceRef dev, CFStringRef key, char *buf, size_t buflen) {
    buf[0] = '\0';
    CFTypeRef ref = IOHIDDeviceGetProperty(dev, key);
    if (!ref || CFGetTypeID(ref) != CFStringGetTypeID()) return;
    CFStringGetCString((CFStringRef)ref, buf, (CFIndex)buflen, kCFStringEncodingUTF8);
}

static void hid_input_callback(void *context, IOReturn result, void *sender,
                               IOHIDReportType type, uint32_t reportID,
                               uint8_t *report, CFIndex reportLength) {
    (void)sender;
    (void)type;
    (void)reportID;
    HidSession *sess = (HidSession *)context;
    if (result == kIOReturnSuccess && report && reportLength > 0) {
        memset(sess->rx_buf, 0, sizeof(sess->rx_buf));
        CFIndex copy_len = reportLength < HID_PACKET_SIZE ? reportLength : HID_PACKET_SIZE;
        memcpy(sess->rx_buf, report, (size_t)copy_len);
        sess->rx_len = copy_len;
        sess->got_report = true;
    }
}

static IOHIDDeviceRef find_and_open_tb_device(IOHIDManagerRef *out_mgr,
                                              int target_pid,
                                              int *found_other_pid) {
    if (found_other_pid) *found_other_pid = 0;

    IOHIDManagerRef mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!mgr) return NULL;

    int vid = TB_VID;
    CFNumberRef vid_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &vid);
    CFMutableDictionaryRef match = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(match, CFSTR(kIOHIDVendorIDKey), vid_num);
    CFRelease(vid_num);

    IOHIDManagerSetDeviceMatching(mgr, match);
    CFRelease(match);

    if (IOHIDManagerOpen(mgr, kIOHIDOptionsTypeNone) != kIOReturnSuccess) {
        CFRelease(mgr);
        return NULL;
    }

    CFSetRef devs = IOHIDManagerCopyDevices(mgr);
    if (!devs) {
        IOHIDManagerClose(mgr, kIOHIDOptionsTypeNone);
        CFRelease(mgr);
        return NULL;
    }

    CFIndex n = CFSetGetCount(devs);
    if (n <= 0) {
        CFRelease(devs);
        IOHIDManagerClose(mgr, kIOHIDOptionsTypeNone);
        CFRelease(mgr);
        return NULL;
    }

    IOHIDDeviceRef *list = calloc((size_t)n, sizeof(IOHIDDeviceRef));
    CFSetGetValues(devs, (const void **)list);

    IOHIDDeviceRef chosen = NULL;
    for (CFIndex i = 0; i < n; i++) {
        IOHIDDeviceRef d = list[i];
        int pid = get_int_prop(d, CFSTR(kIOHIDProductIDKey));
        int up  = get_int_prop(d, CFSTR(kIOHIDPrimaryUsagePageKey));
        int max_out = get_int_prop(d, CFSTR(kIOHIDMaxOutputReportSizeKey));

        if (pid != target_pid) {
            if (found_other_pid && *found_other_pid == 0 && pid > 0) {
                *found_other_pid = pid;
            }
            continue;
        }
        /* Prefer the 64-byte vendor HID interface (UsagePage 0xFF00, MaxOutputReportSize 64) */
        if (up == 0xFF00 || max_out >= 64) {
            chosen = d;
            break;
        }
    }

    /* Fallback if bootloader uses another usage page with 64B reports */
    if (!chosen) {
        for (CFIndex i = 0; i < n; i++) {
            IOHIDDeviceRef d = list[i];
            int pid = get_int_prop(d, CFSTR(kIOHIDProductIDKey));
            if (pid == target_pid) {
                chosen = d;
                break;
            }
        }
    }

    if (chosen) {
        CFRetain(chosen);
    }

    free(list);
    CFRelease(devs);

    if (!chosen) {
        IOHIDManagerClose(mgr, kIOHIDOptionsTypeNone);
        CFRelease(mgr);
        return NULL;
    }

    *out_mgr = mgr;
    return chosen;
}

static void close_tb_device(IOHIDManagerRef mgr, IOHIDDeviceRef dev) {
    if (dev) {
        IOHIDDeviceUnscheduleFromRunLoop(dev, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
        IOHIDDeviceClose(dev, kIOHIDOptionsTypeNone);
        CFRelease(dev);
    }
    if (mgr) {
        IOHIDManagerClose(mgr, kIOHIDOptionsTypeNone);
        CFRelease(mgr);
    }
}

static bool hid_write_64(IOHIDDeviceRef dev, const uint8_t pkt[HID_PACKET_SIZE]) {
    IOReturn kr = IOHIDDeviceSetReport(dev, kIOHIDReportTypeOutput, 0, pkt, HID_PACKET_SIZE);
    if (kr != kIOReturnSuccess) {
        fprintf(stderr, "[ERROR] IOHIDDeviceSetReport failed: 0x%08X\n", (unsigned)kr);
        return false;
    }
    return true;
}

static bool hid_transact_64(IOHIDDeviceRef dev, HidSession *sess,
                            const uint8_t tx[HID_PACKET_SIZE],
                            uint8_t rx_out[HID_PACKET_SIZE],
                            double timeout_sec) {
    /* Drain any stale pending report without sleeping */
    while (CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.0, true) == kCFRunLoopRunHandledSource) {
    }
    sess->got_report = false;

    if (!hid_write_64(dev, tx)) {
        return false;
    }

    double deadline = now_sec() + timeout_sec;
    while (!sess->got_report) {
        double rem = deadline - now_sec();
        if (rem <= 0.0) {
            return false;
        }
        double slice = rem < 0.05 ? rem : 0.05;
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, slice, true);
    }

    if (rx_out) {
        memcpy(rx_out, sess->rx_buf, HID_PACKET_SIZE);
    }
    return true;
}

static void attach_session(IOHIDDeviceRef dev, HidSession *sess) {
    memset(sess, 0, sizeof(*sess));
    IOHIDDeviceScheduleWithRunLoop(dev, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    IOHIDDeviceRegisterInputReportCallback(
        dev, sess->report_buf, sizeof(sess->report_buf), hid_input_callback, sess);
}

static bool is_turtle_beach_app_running(void) {
    int rc = system("pgrep -f '/Applications/Turtle Beach.app/Contents/MacOS/Turtle Beach' >/dev/null 2>&1");
    return (rc == 0);
}

static void print_app_status(IOHIDDeviceRef dev, HidSession *sess) {
    char prod[128], serial[128];
    get_str_prop(dev, CFSTR(kIOHIDProductKey), prod, sizeof(prod));
    get_str_prop(dev, CFSTR(kIOHIDSerialNumberKey), serial, sizeof(serial));
    printf("[CONNECTED] %s (VID 0x%04X, PID 0x%04X — Application Mode)\n",
           prod[0] ? prod : "Stealth Pro Xbox Headset", TB_VID, PID_HALO_X_RX_APP);
    if (serial[0]) {
        printf("  Serial Number : %s\n", serial);
    }

    /* Send read-only +[DiagHelper queryVersion] = [0x0B, 0x11, 0x00...] */
    uint8_t tx[HID_PACKET_SIZE] = {0};
    uint8_t rx[HID_PACKET_SIZE] = {0};
    tx[0] = 0x0B;
    tx[1] = 0x11;

    /* Note: headset may emit unsolicited status packets; wait for matching 0x0B 0x11 reply */
    sess->got_report = false;
    if (hid_write_64(dev, tx)) {
        double deadline = now_sec() + 1.5;
        bool matched = false;
        while (now_sec() < deadline) {
            sess->got_report = false;
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, true);
            if (sess->got_report) {
                memcpy(rx, sess->rx_buf, HID_PACKET_SIZE);
                if (rx[0] == 0x0B && rx[1] == 0x11) {
                    matched = true;
                    break;
                }
            }
        }
        if (matched) {
            uint16_t build = ((uint16_t)rx[4] << 8) | rx[5];
            uint16_t reported_pid = (uint16_t)rx[22] | ((uint16_t)rx[23] << 8);
            printf("  MCU Version   : v%u.%u.%u (Device ID: 0x%04X / %u)\n",
                   rx[2], rx[3], build, reported_pid, reported_pid);
        } else {
            printf("  MCU Version   : (no 0x0B 0x11 reply within 1.5s; last report %02X %02X %02X %02X)\n",
                   rx[0], rx[1], rx[2], rx[3]);
        }
    }
}

static void print_bl_status(IOHIDDeviceRef dev, HidSession *sess) {
    char prod[128];
    get_str_prop(dev, CFSTR(kIOHIDProductKey), prod, sizeof(prod));
    printf("[CONNECTED] %s (VID 0x%04X, PID 0x%04X — PIC32 Bootloader Mode)\n",
           prod[0] ? prod : "Stealth Pro Xbox Headset Bootloader", TB_VID, PID_HALO_X_RX_BL);

    uint8_t tx[HID_PACKET_SIZE] = {0x02, 0x01};
    uint8_t rx[HID_PACKET_SIZE] = {0};
    if (hid_transact_64(dev, sess, tx, rx, 2.0) && rx[0] >= 0x04 && rx[1] == 0x01) {
        printf("  Bootloader    : AN1388 PIC32 HID v%u.%u (len=%u, OK)\n", rx[2], rx[3], rx[0]);
    } else {
        printf("  Bootloader    : QueryInfo failed or timed out (resp: %02X %02X %02X %02X)\n",
               rx[0], rx[1], rx[2], rx[3]);
    }
}

static int cmd_status(void) {
    IOHIDManagerRef mgr = NULL;
    int other_pid = 0;

    if (is_turtle_beach_app_running()) {
        printf("[NOTE] Turtle Beach.app is currently running in the background.\n");
    }

    IOHIDDeviceRef dev = find_and_open_tb_device(&mgr, PID_HALO_X_RX_APP, &other_pid);
    if (dev) {
        HidSession sess;
        attach_session(dev, &sess);
        print_app_status(dev, &sess);
        close_tb_device(mgr, dev);
        return 0;
    }

    dev = find_and_open_tb_device(&mgr, PID_HALO_X_RX_BL, &other_pid);
    if (dev) {
        HidSession sess;
        attach_session(dev, &sess);
        print_bl_status(dev, &sess);
        close_tb_device(mgr, dev);
        return 0;
    }

    if (other_pid != 0) {
        fprintf(stderr,
                "[WARN] Found Turtle Beach USB device PID 0x%04X, not Stealth Pro Xbox Headset "
                "(expected 0x2197 App or 0x219B Bootloader).\n",
                other_pid);
        if (other_pid == PID_HALO_X_TX_APP || other_pid == PID_HALO_P_TX_APP) {
            fprintf(stderr, "       That PID is the Transmitter! Plug USB directly into the Headset USB-C port.\n");
        } else if (other_pid == PID_HALO_P_RX_APP) {
            fprintf(stderr, "       That PID is the PlayStation Headset (0x2196)!\n");
        }
    } else {
        fprintf(stderr, "[ERROR] Stealth Pro Xbox Headset (0x10F5:0x2197 or 0x10F5:0x219B) not detected on USB.\n");
    }
    return 1;
}

static int cmd_jump_to_app(void) {
    IOHIDManagerRef mgr = NULL;
    IOHIDDeviceRef dev = find_and_open_tb_device(&mgr, PID_HALO_X_RX_BL, NULL);
    if (!dev) {
        fprintf(stderr, "[ERROR] Headset is not in PIC32 Bootloader mode (0x10F5:0x219B).\n");
        return 1;
    }
    HidSession sess;
    attach_session(dev, &sess);
    uint8_t tx[HID_PACKET_SIZE] = {0x02, 0x05};
    printf("[BOOTLOADER] Sending JumpToApp (02 05)...\n");
    bool ok = hid_write_64(dev, tx);
    close_tb_device(mgr, dev);
    return ok ? 0 : 1;
}

static int cmd_flash(const char *hex_path) {
    HexImage img;
    printf("[1/6] Verifying Intel HEX firmware image: %s\n", hex_path);
    if (!load_and_verify_ihex(hex_path, &img)) {
        return 1;
    }
    printf("      Verified %zu Intel HEX records (%zu code/data bytes @ 0x%08X..0x%08X).\n",
           img.count, img.total_data_bytes, img.min_addr, img.max_addr);

    if (is_turtle_beach_app_running()) {
        printf("[PREFLIGHT] Quitting background Turtle Beach.app so it cannot interfere with USB bootloader...\n");
        system("killall 'Turtle Beach' >/dev/null 2>&1");
        usleep(600000);
    }

    IOHIDManagerRef mgr = NULL;
    int other_pid = 0;
    IOHIDDeviceRef bl_dev = find_and_open_tb_device(&mgr, PID_HALO_X_RX_BL, &other_pid);

    if (!bl_dev) {
        IOHIDDeviceRef app_dev = find_and_open_tb_device(&mgr, PID_HALO_X_RX_APP, &other_pid);
        if (!app_dev) {
            fprintf(stderr,
                    "[ERROR] Stealth Pro Xbox Headset (0x2197 or 0x219B) not found on USB (other_pid=0x%04X).\n",
                    other_pid);
            free(img.records);
            return 1;
        }

        printf("[2/6] Switching Stealth Pro Xbox Headset (0x2197) into PIC32 Bootloader (0x219B)...\n");
        /* Official +[DiagHelper changeToBootloader] 64-byte packet */
        static const uint8_t enter_bl[HID_PACKET_SIZE] = {
            0x03, 0x00, 0xB3, 0x29, 0x16, 0x28, 0xE6, 0xA4,
            0x21, 0x61, 0xD3, 0xF4, 0x24, 0xC6, 0x69, 0xBF,
            0x5D
        };
        if (!hid_write_64(app_dev, enter_bl)) {
            close_tb_device(mgr, app_dev);
            free(img.records);
            return 1;
        }
        close_tb_device(mgr, app_dev);
        mgr = NULL;

        /* Poll up to 15 seconds for 0x10F5:0x219B PIC32 bootloader enumeration */
        double deadline = now_sec() + 15.0;
        while (now_sec() < deadline) {
            usleep(250000);
            bl_dev = find_and_open_tb_device(&mgr, PID_HALO_X_RX_BL, NULL);
            if (bl_dev) break;
        }
        if (!bl_dev) {
            fprintf(stderr, "[ERROR] Timed out waiting for PIC32 Bootloader (0x10F5:0x219B) to enumerate.\n");
            free(img.records);
            return 1;
        }
    } else {
        printf("[2/6] Headset is already in PIC32 Bootloader mode (0x10F5:0x219B).\n");
    }

    HidSession sess;
    attach_session(bl_dev, &sess);
    /* Give macOS DriverKit AppleUserUSBHostHIDDevice time to start its input report pipe */
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.8, false);

    /* Step 3: QueryInfo twice (exact match to FirmwareUpdateProcess::programFirmwareForPIC32:) */
    printf("[3/6] Handshaking with PIC32 AN1388 Bootloader (QueryInfo x2)...\n");
    uint8_t q_tx[HID_PACKET_SIZE] = {0x02, 0x01};
    uint8_t rx[HID_PACKET_SIZE] = {0};
    int ok_queries = 0;
    for (int attempt = 0; attempt < 6 && ok_queries < 2; attempt++) {
        memset(rx, 0, sizeof(rx));
        if (hid_transact_64(bl_dev, &sess, q_tx, rx, 2.0) && rx[0] >= 0x04 && rx[1] == 0x01) {
            ok_queries++;
        } else {
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.3, false);
        }
    }
    if (ok_queries < 2) {
        fprintf(stderr, "[ERROR] Bootloader QueryInfo failed (resp: %02X %02X %02X %02X)\n",
                rx[0], rx[1], rx[2], rx[3]);
        close_tb_device(mgr, bl_dev);
        free(img.records);
        return 1;
    }
    printf("      Bootloader handshake OK (PIC32 HID BL v%u.%u).\n", rx[2], rx[3]);

    /* Step 4: Erase Flash ([0x02, 0x02, ...]) */
    printf("[4/6] Erasing PIC32 application flash (takes ~3-5 seconds)...\n");
    uint8_t erase_tx[HID_PACKET_SIZE] = {0x02, 0x02};
    memset(rx, 0, sizeof(rx));
    double erase_start = now_sec();
    if (!hid_transact_64(bl_dev, &sess, erase_tx, rx, 15.0) || rx[0] < 0x02 || rx[1] != 0x02) {
        fprintf(stderr, "[ERROR] Bootloader EraseFlash failed (resp: %02X %02X %02X %02X)\n",
                rx[0], rx[1], rx[2], rx[3]);
        close_tb_device(mgr, bl_dev);
        free(img.records);
        return 1;
    }
    /* Ensure at least 1.0s post-erase settle while keeping runloop responsive */
    while (now_sec() - erase_start < 1.0) {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, true);
    }
    printf("      EraseFlash complete (%.2fs).\n", now_sec() - erase_start);

    /* Step 5: Write all Intel HEX records */
    printf("[5/6] Programming %zu records...\n", img.count);
    double write_start = now_sec();
    int last_pct = -1;

    for (size_t i = 0; i < img.count; i++) {
        const HexRecord *r = &img.records[i];
        uint8_t w_tx[HID_PACKET_SIZE] = {0};
        w_tx[0] = (uint8_t)(r->len + 7);
        w_tx[1] = 0x03;
        memcpy(&w_tx[2], r->raw, r->raw_len);

        bool rec_ok = false;
        for (int retry = 0; retry < 3; retry++) {
            memset(rx, 0, sizeof(rx));
            if (hid_transact_64(bl_dev, &sess, w_tx, rx, 3.0) && rx[3] == 0x00) {
                rec_ok = true;
                break;
            }
            usleep(20000);
        }
        if (!rec_ok) {
            fprintf(stderr,
                    "\n[ERROR] WriteFlashRecord failed at record %zu/%zu (addr=0x%04X, type=0x%02X, "
                    "resp=%02X %02X %02X %02X).\n"
                    "        Headset remains safely in PIC32 Bootloader (0x219B); run --restore-stock to retry.\n",
                    i + 1, img.count, r->addr, r->type, rx[0], rx[1], rx[2], rx[3]);
            close_tb_device(mgr, bl_dev);
            free(img.records);
            return 1;
        }

        int pct = (int)(((i + 1) * 100) / img.count);
        if (pct != last_pct && (pct % 5 == 0 || i + 1 == img.count)) {
            printf("\r      Progress: %3d%% (%zu / %zu records)", pct, i + 1, img.count);
            fflush(stdout);
            last_pct = pct;
        }
    }
    printf("\n      Programming complete in %.2fs.\n", now_sec() - write_start);

    /* Step 6: SignFlash (02 06) + JumpToApp (02 05) */
    printf("[6/6] Signing PIC32 flash (02 06) and rebooting into application (02 05)...\n");
    uint8_t sign_tx[HID_PACKET_SIZE] = {0x02, 0x06};
    memset(rx, 0, sizeof(rx));
    if (!hid_transact_64(bl_dev, &sess, sign_tx, rx, 5.0) || rx[0] < 0x02 || rx[1] != 0x06) {
        fprintf(stderr, "[ERROR] SignFlash failed (resp: %02X %02X %02X %02X)\n",
                rx[0], rx[1], rx[2], rx[3]);
        close_tb_device(mgr, bl_dev);
        free(img.records);
        return 1;
    }
    usleep(500000);

    uint8_t jmp_tx[HID_PACKET_SIZE] = {0x02, 0x05};
    hid_write_64(bl_dev, jmp_tx);
    close_tb_device(mgr, bl_dev);
    mgr = NULL;
    free(img.records);

    /* Wait up to 12 seconds for 0x10F5:0x2197 to re-enumerate in Application mode */
    printf("      Waiting for Stealth Pro Xbox Headset (0x2197) to reboot...\n");
    IOHIDDeviceRef verify_dev = NULL;
    double deadline = now_sec() + 12.0;
    while (now_sec() < deadline) {
        usleep(300000);
        verify_dev = find_and_open_tb_device(&mgr, PID_HALO_X_RX_APP, NULL);
        if (verify_dev) break;
    }

    if (verify_dev) {
        HidSession vsess;
        attach_session(verify_dev, &vsess);
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1.0, false);
        print_app_status(verify_dev, &vsess);
        close_tb_device(mgr, verify_dev);
        printf("[SUCCESS] Firmware update verified and headset is running!\n");
        return 0;
    } else {
        fprintf(stderr, "[WARN] Headset did not re-enumerate within 12s; check `./flash_stealth_pro --status`.\n");
        return 1;
    }
}

static void get_exe_dir(char *out_dir, size_t len) {
    char path[1024];
    uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size) == 0) {
        char *resolved = realpath(path, NULL);
        if (resolved) {
            snprintf(out_dir, len, "%s", dirname(resolved));
            free(resolved);
            return;
        }
    }
    snprintf(out_dir, len, ".");
}

static void usage(const char *prog) {
    printf("Usage:\n");
    printf("  %s --status             Read-only USB check & firmware version query\n", prog);
    printf("  %s --flash-patched      Flash custom wheel/button firmware (stealth_pro_xbox_headset_PATCHED.hex)\n", prog);
    printf("  %s --restore-stock      Restore 100%% factory v4.14.1311 firmware (stock_fw/8599_firmware.hex)\n", prog);
    printf("  %s --flash <file.hex>   Flash a specific PIC32 Intel HEX file\n", prog);
    printf("  %s --jump-to-app        Exit PIC32 bootloader (0x219B) without flashing\n", prog);
    printf("  %s --verify-hex <file>  Validate Intel HEX checksums & PIC32 address range offline\n", prog);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        usage(argv[0]);
        return 1;
    }

    char dir[1024];
    get_exe_dir(dir, sizeof(dir));

    if (strcmp(argv[1], "--status") == 0) {
        return cmd_status();
    } else if (strcmp(argv[1], "--verify-hex") == 0 && argc >= 3) {
        HexImage img;
        if (!load_and_verify_ihex(argv[2], &img)) return 1;
        printf("[OK] %s: %zu valid records (%zu bytes @ 0x%08X..0x%08X)\n",
               argv[2], img.count, img.total_data_bytes, img.min_addr, img.max_addr);
        free(img.records);
        return 0;
    } else if (strcmp(argv[1], "--jump-to-app") == 0) {
        return cmd_jump_to_app();
    } else if (strcmp(argv[1], "--flash-patched") == 0) {
        char path[1200];
        snprintf(path, sizeof(path), "%s/stealth_pro_xbox_headset_PATCHED.hex", dir);
        return cmd_flash(path);
    } else if (strcmp(argv[1], "--restore-stock") == 0) {
        char path[1200];
        snprintf(path, sizeof(path), "%s/stock_fw/8599_firmware.hex", dir);
        return cmd_flash(path);
    } else if (strcmp(argv[1], "--flash") == 0 && argc >= 3) {
        return cmd_flash(argv[2]);
    } else {
        usage(argv[0]);
        return 1;
    }
}
