#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define VID_LOGITECH        0x046D

#define REP_LONG            0x11
#define LEN_SHORT           7
#define LEN_LONG            20
#define LEN_VERY_LONG       64

#define DEV_WIRED           0xFF
#define ROOT_INDEX          0x00
#define ROOT_GET_FEATURE    0x0B
#define PAGE_REV_LIGHTS     0x807A
#define SOFTWARE_ID         0x0D
#define ARM_GAP_MS          4

static int g_verbose = 0;

static void log_msg(const char *fmt, ...) {
    if (!g_verbose) return;
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

static int is_xbox_pid(USHORT pid) {
    return pid == 0xC26D || pid == 0xC26E || pid == 0xC54D;
}

static int is_classic_pid(USHORT pid) {
    return pid == 0xC266 || pid == 0xC24F || pid == 0xC29B; // G923 PS, G29, G27
}

static int stristr_contains(const char *haystack, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return 1;
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return 1;
    }
    return 0;
}

static void get_group_stem(const char *path, char *out, size_t outSize) {
    const char *p = path;
    const char *col = NULL;
    while (*p) {
        if (p[0] == '&' &&
            tolower((unsigned char)p[1]) == 'c' &&
            tolower((unsigned char)p[2]) == 'o' &&
            tolower((unsigned char)p[3]) == 'l') {
            col = p;
            break;
        }
        p++;
    }
    size_t len = col ? (size_t)(col - path) : strlen(path);
    if (len >= outSize) len = outSize - 1;
    memcpy(out, path, len);
    out[len] = '\0';
}

static int hid_write_timeout(HANDLE h, const uint8_t *buf, DWORD len, DWORD timeoutMs) {
    OVERLAPPED ov;
    memset(&ov, 0, sizeof(ov));
    ov.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!ov.hEvent) return 0;

    DWORD written = 0;
    BOOL ok = WriteFile(h, buf, len, &written, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(ov.hEvent, timeoutMs) == WAIT_OBJECT_0) {
            ok = GetOverlappedResult(h, &ov, &written, FALSE);
        } else {
            CancelIoEx(h, &ov);
            ok = FALSE;
        }
    }
    CloseHandle(ov.hEvent);
    return ok ? 1 : 0;
}

static DWORD hid_read_timeout(HANDLE h, uint8_t *buf, DWORD len, DWORD timeoutMs) {
    OVERLAPPED ov;
    memset(&ov, 0, sizeof(ov));
    ov.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!ov.hEvent) return 0;

    DWORD nread = 0;
    BOOL ok = ReadFile(h, buf, len, &nread, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(ov.hEvent, timeoutMs) == WAIT_OBJECT_0) {
            ok = GetOverlappedResult(h, &ov, &nread, FALSE);
        } else {
            CancelIoEx(h, &ov);
            ok = FALSE;
        }
    }
    CloseHandle(ov.hEvent);
    return ok ? nread : 0;
}

static uint8_t fn_byte(int fn) {
    return (uint8_t)((fn << 4) | SOFTWARE_ID);
}

static uint8_t read_feature_reply(HANDLE h, DWORD readLen) {
    if (h == INVALID_HANDLE_VALUE) return 0;
    uint8_t buf[LEN_VERY_LONG];
    if (readLen > sizeof(buf)) readLen = sizeof(buf);

    for (int attempt = 0; attempt < 6; attempt++) {
        memset(buf, 0, sizeof(buf));
        DWORD n = hid_read_timeout(h, buf, readLen, 250);
        if (n == 0) return 0;
        log_msg("  reply (%lu B): %02X %02X %02X %02X %02X %02X\n",
                n, buf[0], buf[1], buf[2], buf[3], buf[4], buf[5]);
        if (n < 5) continue;
        if (buf[1] != DEV_WIRED || buf[2] != ROOT_INDEX) continue;
        if (buf[3] == 0xFF) {
            log_msg("  HID++ error 0xFF\n");
            return 0xFF;
        }
        uint8_t idx = buf[4];
        if (idx != 0 && idx < 0x80) {
            return idx;
        }
    }
    return 0;
}

static int xbox_clear_leds(HANDLE hCmd, DWORD cmdOutLen, HANDLE hReply, DWORD replyInLen) {
    // 1. Resolve HID++ feature 0x807A (Rev Lights)
    uint8_t req[LEN_LONG];
    memset(req, 0, sizeof(req));
    req[0] = REP_LONG;
    req[1] = DEV_WIRED;
    req[2] = ROOT_INDEX;
    req[3] = ROOT_GET_FEATURE;
    req[4] = (uint8_t)(PAGE_REV_LIGHTS >> 8);
    req[5] = (uint8_t)(PAGE_REV_LIGHTS & 0xFF);
    req[6] = 0x00;

    // Start an overlapped read on reply handle before writing so we never miss a fast reply
    OVERLAPPED ovR;
    memset(&ovR, 0, sizeof(ovR));
    uint8_t preBuf[LEN_VERY_LONG];
    memset(preBuf, 0, sizeof(preBuf));
    int preReadActive = 0;
    HANDLE primaryRead = (hReply != INVALID_HANDLE_VALUE) ? hReply : hCmd;
    DWORD primaryInLen = (hReply != INVALID_HANDLE_VALUE) ? replyInLen : cmdOutLen;
    if (primaryInLen > sizeof(preBuf)) primaryInLen = sizeof(preBuf);

    ovR.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    DWORD preN = 0;
    BOOL preOk = FALSE;
    if (ovR.hEvent) {
        preOk = ReadFile(primaryRead, preBuf, primaryInLen, &preN, &ovR);
        if (preOk || GetLastError() == ERROR_IO_PENDING) {
            preReadActive = 1;
        }
    }

    log_msg("Sending getFeature(0x807A) (%lu bytes)...\n", cmdOutLen);
    if (!hid_write_timeout(hCmd, req, cmdOutLen, 250)) {
        log_msg("Write getFeature failed (err=%lu)\n", GetLastError());
        if (preReadActive) CancelIoEx(primaryRead, &ovR);
        if (ovR.hEvent) CloseHandle(ovR.hEvent);
        return 0;
    }

    uint8_t feat = 0;
    if (preReadActive) {
        if (!preOk) {
            if (WaitForSingleObject(ovR.hEvent, 300) == WAIT_OBJECT_0) {
                preOk = GetOverlappedResult(primaryRead, &ovR, &preN, FALSE);
            } else {
                CancelIoEx(primaryRead, &ovR);
                preOk = FALSE;
            }
        }
        if (preOk && preN >= 5) {
            log_msg("  reply (%lu B): %02X %02X %02X %02X %02X %02X\n",
                    preN, preBuf[0], preBuf[1], preBuf[2], preBuf[3], preBuf[4], preBuf[5]);
            if (preBuf[1] == DEV_WIRED && preBuf[2] == ROOT_INDEX && preBuf[3] != 0xFF &&
                preBuf[4] != 0 && preBuf[4] < 0x80) {
                feat = preBuf[4];
            }
        }
    }
    if (ovR.hEvent) CloseHandle(ovR.hEvent);

    if (feat == 0) {
        feat = read_feature_reply(primaryRead, primaryInLen);
    }
    if (feat == 0 && hReply != INVALID_HANDLE_VALUE) {
        feat = read_feature_reply(hCmd, cmdOutLen);
    }
    if (feat == 0 || feat == 0xFF) {
        log_msg("Failed to resolve feature 0x807A.\n");
        return 0;
    }
    log_msg("Resolved feature 0x807A -> index 0x%02X\n", feat);

    // 2. Arm rev lights (matches standard G923 HID++ sequence)
    const int armFns[] = { 0, 1, 2, 3, 0 };
    const uint8_t armP1[] = { 0x00, 0x00, 0x00, 0x02, 0x00 };
    for (int i = 0; i < 5; i++) {
        uint8_t arm[LEN_LONG];
        memset(arm, 0, sizeof(arm));
        arm[0] = REP_LONG;
        arm[1] = DEV_WIRED;
        arm[2] = feat;
        arm[3] = fn_byte(armFns[i]);
        arm[4] = armP1[i];
        if (!hid_write_timeout(hCmd, arm, cmdOutLen, 250)) {
            log_msg("ARM fn%d failed\n", armFns[i]);
            return 0;
        }
        Sleep(ARM_GAP_MS);
    }

    // 3. Send level 0 (all rev LEDs off)
    uint8_t shortCmd[LEN_LONG];
    memset(shortCmd, 0, sizeof(shortCmd));
    shortCmd[0] = REP_LONG;
    shortCmd[1] = DEV_WIRED;
    shortCmd[2] = feat;
    shortCmd[3] = fn_byte(2);
    if (!hid_write_timeout(hCmd, shortCmd, cmdOutLen, 250)) {
        log_msg("SendPair fn2 failed\n");
        return 0;
    }

    uint8_t longCmd[LEN_LONG];
    memset(longCmd, 0, sizeof(longCmd));
    longCmd[0] = REP_LONG;
    longCmd[1] = DEV_WIRED;
    longCmd[2] = feat;
    longCmd[3] = fn_byte(6);
    longCmd[4] = 0x00;
    longCmd[5] = 0x01;
    longCmd[6] = 0x00;
    longCmd[7] = 0x0A;
    longCmd[8] = 0x00;
    longCmd[9] = 0x00; // level 0 = all LEDs off
    if (!hid_write_timeout(hCmd, longCmd, LEN_LONG, 250)) {
        log_msg("SendPair fn6 failed\n");
        return 0;
    }

    log_msg("Successfully cleared G923 Xbox/PC rev LEDs (level 0).\n");
    return 1;
}

typedef struct {
    char stem[512];
    char cmdPath[512];
    DWORD cmdOutLen;
    char replyPath[512];
    DWORD replyInLen;
} XboxGroup;

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--verbose") == 0) {
            g_verbose = 1;
        }
    }

    GUID hidGuid;
    HidD_GetHidGuid(&hidGuid);
    HDEVINFO devs = SetupDiGetClassDevsA(&hidGuid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devs == INVALID_HANDLE_VALUE) {
        log_msg("SetupDiGetClassDevsA failed.\n");
        return 1;
    }

    XboxGroup groups[8];
    int groupCount = 0;
    int clearedAny = 0;

    SP_DEVICE_INTERFACE_DATA ifData;
    ifData.cbSize = sizeof(ifData);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(devs, NULL, &hidGuid, i, &ifData); i++) {
        DWORD reqSize = 0;
        SetupDiGetDeviceInterfaceDetailA(devs, &ifData, NULL, 0, &reqSize, NULL);
        if (reqSize == 0) continue;

        PSP_DEVICE_INTERFACE_DETAIL_DATA_A detail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_A)malloc(reqSize);
        if (!detail) continue;
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A);

        if (SetupDiGetDeviceInterfaceDetailA(devs, &ifData, detail, reqSize, NULL, NULL)) {
            if (stristr_contains(detail->DevicePath, "vid_046d")) {
                HANDLE h = CreateFileA(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
                if (h != INVALID_HANDLE_VALUE) {
                    HIDD_ATTRIBUTES attrs;
                    attrs.Size = sizeof(attrs);
                    if (HidD_GetAttributes(h, &attrs) && attrs.VendorID == VID_LOGITECH) {
                        PHIDP_PREPARSED_DATA ppd = NULL;
                        HIDP_CAPS caps;
                        memset(&caps, 0, sizeof(caps));
                        if (HidD_GetPreparsedData(h, &ppd)) {
                            HidP_GetCaps(ppd, &caps);
                            HidD_FreePreparsedData(ppd);
                        }

                        if (is_classic_pid(attrs.ProductID) && caps.OutputReportByteLength >= 8) {
                            uint8_t classicOff[8] = { 0x00, 0xF8, 0x12, 0x00, 0x00, 0x00, 0x00, 0x01 };
                            if (hid_write_timeout(h, classicOff, 8, 250)) {
                                log_msg("Cleared Logitech wheel LEDs (PID=0x%04X).\n", attrs.ProductID);
                                clearedAny = 1;
                            }
                        } else if (is_xbox_pid(attrs.ProductID) &&
                                   !stristr_contains(detail->DevicePath, "mi_01") &&
                                   !stristr_contains(detail->DevicePath, "mi_02")) {
                            char stem[512];
                            get_group_stem(detail->DevicePath, stem, sizeof(stem));
                            int gi = -1;
                            for (int g = 0; g < groupCount; g++) {
                                if (_stricmp(groups[g].stem, stem) == 0) { gi = g; break; }
                            }
                            if (gi < 0 && groupCount < 8) {
                                gi = groupCount++;
                                memset(&groups[gi], 0, sizeof(groups[gi]));
                                snprintf(groups[gi].stem, sizeof(groups[gi].stem), "%s", stem);
                            }
                            if (gi >= 0) {
                                if (caps.OutputReportByteLength == LEN_SHORT && groups[gi].cmdOutLen != LEN_SHORT) {
                                    snprintf(groups[gi].cmdPath, sizeof(groups[gi].cmdPath), "%s", detail->DevicePath);
                                    groups[gi].cmdOutLen = LEN_SHORT;
                                } else if (caps.OutputReportByteLength == LEN_LONG && groups[gi].cmdOutLen == 0) {
                                    snprintf(groups[gi].cmdPath, sizeof(groups[gi].cmdPath), "%s", detail->DevicePath);
                                    groups[gi].cmdOutLen = LEN_LONG;
                                } else if (caps.OutputReportByteLength == LEN_VERY_LONG && groups[gi].replyPath[0] == '\0') {
                                    snprintf(groups[gi].replyPath, sizeof(groups[gi].replyPath), "%s", detail->DevicePath);
                                    groups[gi].replyInLen = caps.InputReportByteLength;
                                }
                            }
                        }
                    }
                    CloseHandle(h);
                }
            }
        }
        free(detail);
    }
    SetupDiDestroyDeviceInfoList(devs);

    for (int g = 0; g < groupCount; g++) {
        if (groups[g].cmdPath[0] == '\0') continue;
        log_msg("Trying Xbox/PC G923 group:\n  CMD:   %s (out=%lu)\n  REPLY: %s (in=%lu)\n",
                groups[g].cmdPath, groups[g].cmdOutLen,
                groups[g].replyPath[0] ? groups[g].replyPath : "(none)", groups[g].replyInLen);

        HANDLE hCmd = CreateFileA(groups[g].cmdPath, GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        if (hCmd == INVALID_HANDLE_VALUE) {
            log_msg("  Failed to open CMD handle (err=%lu)\n", GetLastError());
            continue;
        }
        HANDLE hReply = INVALID_HANDLE_VALUE;
        if (groups[g].replyPath[0] != '\0') {
            hReply = CreateFileA(groups[g].replyPath, GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        }

        if (xbox_clear_leds(hCmd, groups[g].cmdOutLen, hReply, groups[g].replyInLen)) {
            clearedAny = 1;
        }

        if (hReply != INVALID_HANDLE_VALUE) CloseHandle(hReply);
        CloseHandle(hCmd);
    }

    if (!clearedAny) {
        log_msg("No supported Logitech wheel responded.\n");
        return 1;
    }
    return 0;
}
