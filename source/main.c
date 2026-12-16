#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <ctype.h>
#include <errno.h>
#include <stdatomic.h>
#include <sys/sys_time.h>
#include <sys/timer.h>

#include <sys/thread.h>
#include <sys/mutex.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/net.h>
#include <net/netctl.h>
#include <sysmodule/sysmodule.h>
#include <sysutil/sysutil.h>
#include <io/pad.h>
#include <lv2/sysfs.h>

#include "gfx.h"
#include "net_io.h"
#include "boot_trace.h"
#include "qr.h"
#include "webman.h"
#include "send_update.h"

#define HTTP_PORT 8080
#define UDP_PORT  48080
#define IO_BUF_SZ 65536
enum { HTTP_WORKERS = 3, HTTP_HEADER_MS = 4000, HTTP_CHUNK_MS = 60000, HTTP_IDLE_MS = 15000 };

/* App state */
static atomic_int g_running   = 1;
static atomic_int g_listening = 0;
static atomic_int g_stopping;

static sys_mutex_t g_lock;
static char g_ip[64];
static char g_url[128];
static bool g_listener_failed;

/* QR state */
static uint8_t g_qr_mod[33 * 33];
static int g_qr_size = 0;

/* Transfer status (protected by g_lock) */
static int      g_tx_active = 0;
static uint64_t g_tx_done = 0;
static uint64_t g_tx_total = 0;
static int      g_rx_count = 0;
static bool     g_file_busy;

/* Sockets & threads */
static int g_http_sock = -1;
static int g_udp_sock  = -1;
static sys_ppu_thread_t g_http_tid[HTTP_WORKERS];
static sys_ppu_thread_t g_udp_tid  = 0;
static unsigned g_http_count;
static atomic_uint g_http_done;
static atomic_int g_udp_done;
static uint8_t http_buffer[IO_BUF_SZ];
static int g_udp_tid_valid  = 0;

static void sys_cb(uint64_t status, uint64_t param, void *userdata)
{
    (void)param;
    (void)userdata;
    if (status == SYSUTIL_EXIT_GAME) {
        g_running = 0;
    }
}

static void url_decode(char *dst, const char *src, size_t max_len)
{
    size_t i = 0;
    while (*src && i + 1 < max_len) {
        if (*src == '%' && isxdigit((unsigned char)src[1]) && isxdigit((unsigned char)src[2])) {
            char hex[3] = { src[1], src[2], 0 };
            dst[i++] = (char)strtol(hex, NULL, 16);
            src += 3;
        } else if (*src == '+') {
            dst[i++] = ' ';
            src++;
        } else {
            dst[i++] = *src++;
        }
    }
    dst[i] = '\0';
}

static void ensure_folder(const char *folder)
{
    sysFSStat info;
    if (sysFsStat(folder, &info) != 0) sysFsMkdir(folder, 0755);
}

static int ends_with_ci(const char *str, const char *suffix)
{
    if (!str || !suffix) return 0;
    size_t slen = strlen(str);
    size_t xlen = strlen(suffix);
    if (slen < xlen) return 0;
    return strcasecmp(str + slen - xlen, suffix) == 0;
}

static int parse_header_ci(const char *hdr, const char *key, char *out, size_t max_out)
{
    size_t klen = strlen(key);
    const char *p = hdr;
    while (p && *p) {
        const char *eol = strstr(p, "\r\n");
        size_t llen = eol ? (size_t)(eol - p) : strlen(p);
        if (llen > klen + 1 && strncasecmp(p, key, klen) == 0 && p[klen] == ':') {
            const char *v = p + klen + 1;
            while (*v == ' ' || *v == '\t') v++;
            size_t vlen = (size_t)((p + llen) - v);
            if (vlen >= max_out) vlen = max_out - 1;
            memcpy(out, v, vlen);
            out[vlen] = '\0';
            return 1;
        }
        if (!eol) break;
        p = eol + 2;
    }
    return 0;
}

static void send_reply(int fd, const char *data, size_t len)
{
    fenix_net_send_all(fd, data, len, fenix_net_deadline(5000), &g_stopping);
}

#include <math.h>
#include "fenix_brand.h"

static texture_t g_fenix_logo;
static int turkish, menu, webman_prompted, queue_active;
static uint64_t queue_touch;
#define WEBMAN_PREF "/dev_hdd0/game/PSDROP001/USRDIR/webman-offer.dat"
static struct { char id[64], path[300]; } uploaded[128];
static unsigned uploaded_next;
#define TR(t,e) (turkish ? (t) : (e))

enum { FILE_PKG, FILE_ISO, FILE_OTHER, FILE_GROUPS };
enum { FILE_SAVED, FILE_INTERRUPTED, FILE_WRITE_ERROR, FILE_EXISTS };
static const char *const file_folders[FILE_GROUPS] = {
    "/dev_hdd0/packages", "/dev_hdd0/PS3ISO", "/dev_hdd0/PS3_DROP"
};
typedef struct ReceivedFile {
    struct ReceivedFile *older, *newer;
    char name[241], id[64];
    unsigned sequence;
    int result;
} ReceivedFile;
static struct {
    ReceivedFile *first, *last;
    unsigned count, failures, saved;
} received_files[FILE_GROUPS];
static ReceivedFile *selected_file;
static int selected_group = FILE_OTHER;
static unsigned file_list_revision;
static uint64_t selected_since;
static bool scrolling_name;
static char delete_name[241], delete_id[64];
static int delete_result;
static int webman_back;
static bool console_handoff;

static int file_group(const char *name)
{
    if (ends_with_ci(name, ".pkg")) return FILE_PKG;
    if (ends_with_ci(name, ".iso")) return FILE_ISO;
    return FILE_OTHER;
}

/* Called with the transfer lock held. A successful resume updates the failed row. */
static void remember_file(int group, const char *name, const char *id, int result)
{
    if (received_files[group].failures) {
        for (ReceivedFile *file = received_files[group].first; file; file = file->older) {
            if (file->result == FILE_SAVED || strcmp(file->id, id) || strcmp(file->name, name)) continue;
            if (result == FILE_SAVED) {
                received_files[group].failures--;
                received_files[group].saved++;
            }
            file->result = result;
            file_list_revision++;
            return;
        }
    }
    ReceivedFile *file = malloc(sizeof(*file));
    if (!file) return;
    snprintf(file->name, sizeof(file->name), "%s", name);
    snprintf(file->id, sizeof(file->id), "%s", id);
    file->result = result;
    file->sequence = ++received_files[group].count;
    if (result == FILE_SAVED) received_files[group].saved++;
    else received_files[group].failures++;
    file->newer = NULL;
    file->older = received_files[group].first;
    if (file->older) file->older->newer = file;
    else received_files[group].last = file;
    received_files[group].first = file;
    file_list_revision++;
    if (!selected_file) {
        selected_file = file;
        selected_group = group;
        selected_since = sys_time_get_system_time();
    }
}

static void transfer_failed(int group, const char *name, const char *id, int result)
{
    sysMutexLock(g_lock, 0);
    remember_file(group, name, id, result);
    g_tx_active = -1;
    sysMutexUnlock(g_lock);
}

/* The transfer lock protects the list, the selected row and stored file references. */
static void detach_file(int group, ReceivedFile *file)
{
    if (file->newer) file->newer->older = file->older;
    else received_files[group].first = file->older;
    if (file->older) file->older->newer = file->newer;
    else received_files[group].last = file->newer;
    for (ReceivedFile *newer = file->newer; newer; newer = newer->newer) newer->sequence--;
    received_files[group].count--;
    if (file->result == FILE_SAVED) {
        received_files[group].saved--;
        g_rx_count--;
    } else received_files[group].failures--;
    if (selected_file == file) {
        selected_file = file->older ? file->older : file->newer;
        for (int i = 0; !selected_file && i < FILE_GROUPS; ++i) {
            if (received_files[i].first) {
                selected_file = received_files[i].first;
                selected_group = i;
            }
        }
        selected_since = sys_time_get_system_time();
    }
    free(file);
    file_list_revision++;
}

static void forget_saved_path(const char *path)
{
    for (unsigned i = 0; i < 128; ++i)
        if (!strcmp(uploaded[i].path, path)) uploaded[i].id[0] = uploaded[i].path[0] = 0;
}

static void release_file_request(void)
{
    sysMutexLock(g_lock, 0);
    g_file_busy = false;
    sysMutexUnlock(g_lock);
}

static int delete_transfer(const char *name, const char *id)
{
    int group = file_group(name), status = 404;
    sysMutexLock(g_lock, 0);
    if (queue_active || g_tx_active > 0 || g_file_busy) status = 409;
    else for (ReceivedFile *file = received_files[group].first; file; file = file->older) {
        if (strcmp(file->name, name) || strcmp(file->id, id) || file->result == FILE_EXISTS) continue;
        char path[300];
        bool saved = file->result == FILE_SAVED;
        if (saved) snprintf(path, sizeof(path), "%s/%s", file_folders[group], file->name);
        else snprintf(path, sizeof(path), "%s/.%s.part", file_folders[group], file->id);
        g_file_busy = true;
        sysMutexUnlock(g_lock);
        bool removed = unlink(path) == 0 || errno == ENOENT;
        sysMutexLock(g_lock, 0);
        g_file_busy = false;
        if (!removed) { status = 500; break; }
        if (saved) forget_saved_path(path);
        detach_file(group, file);
        status = 200;
        break;
    }
    sysMutexUnlock(g_lock);
    return status;
}

static bool recover_replacement(const char *destination, const char *backup)
{
    sysFSStat info;
    if (sysFsStat(backup, &info) != 0) return true;
    if (sysFsStat(destination, &info) != 0) return rename(backup, destination) == 0;
    return unlink(backup) == 0;
}

static bool finish_transfer(const char *partial, const char *destination, const char *backup, bool replace)
{
    if (rename(partial, destination) == 0) return true;
    if (!replace || !*backup) return false;
    sysFSStat info;
    if (sysFsStat(destination, &info) != 0 || sysFsStat(backup, &info) == 0 ||
        rename(destination, backup) != 0) return false;
    if (rename(partial, destination) != 0) {
        rename(backup, destination);
        return false;
    }
    unlink(backup);
    return true;
}

static void reply_offset(int fd, int status, uint64_t offset)
{
    char body[64], header[160];
    int n = snprintf(body, sizeof(body), "{\"offset\":%llu}", (unsigned long long)offset);
    int h = snprintf(header, sizeof(header),
        "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
        status, status == 200 ? "OK" : status == 409 ? "Conflict" : status == 503 ? "Service Unavailable" : "Error", n);
    send_reply(fd, header, h);
    send_reply(fd, body, n);
}

static int read_number(const char *text, uint64_t *out)
{
    char *end;
    if (*text < '0' || *text > '9') return 0;
    errno = 0;
    *out = strtoull(text, &end, 10);
    return errno == 0 && *end == 0 && *out <= 0x7fffffffffffffffULL;
}

static void receive_file(int cfd, const char *encoded, char *header,
                         const char *initial, size_t initial_len, uint8_t *buffer, bool query)
{
    char name[1024], destination[300], partial[450], backup[300];
    char field[64], id[64];
    uint64_t length = 0, offset = 0, total;
    url_decode(name, encoded, sizeof(name));
    size_t n = strlen(name);
    if (!n || n > 240 || name[0] == '.' || strpbrk(name, "/\\:") ||
        !parse_header_ci(header, "X-Fenix-Id", id, sizeof(id)) ||
        strlen(id) != 64 - 1 || strspn(id, "0123456789abcdef") != strlen(id) ||
        !parse_header_ci(header, "X-Fenix-Size", field, sizeof(field)) || !read_number(field, &total) ||
        (!query && (!parse_header_ci(header, "X-Fenix-Offset", field, sizeof(field)) || !read_number(field, &offset) ||
        !parse_header_ci(header, "Content-Length", field, sizeof(field)) || !read_number(field, &length) ||
        offset > total || length > total - offset || length > 4 * 1024 * 1024 ||
        (length == 0 && offset != total) || initial_len > length))) {
        reply_offset(cfd, 400, 0);
        return;
    }
    for (size_t i = 0; i < n; ++i) {
        if ((unsigned char)name[i] < 32) { reply_offset(cfd, 400, 0); return; }
    }
    int group = file_group(name);
    const char *dir = file_folders[group];
    char option[8];
    bool replace = parse_header_ci(header, "X-Fenix-Replace", option, sizeof(option)) && !strcmp(option, "1");
    bool quiet = parse_header_ci(header, "X-Fenix-Probe", option, sizeof(option)) && !strcmp(option, "1");
    bool check_existing = query && parse_header_ci(header, "X-Fenix-Check-Existing", option, sizeof(option)) &&
        !strcmp(option, "1");
    snprintf(destination, sizeof(destination), "%s/%s", dir, name);
    snprintf(partial, sizeof(partial), "%s/.%s.part", dir, id);
    snprintf(backup, sizeof(backup), "%s/.%s.fenix-bak", dir, name);
    if (strlen(encoded) >= 1000) { reply_offset(cfd, 400, 0); return; }
    if (!query) ensure_folder(dir);
    if (!recover_replacement(destination, backup)) {
        transfer_failed(group, name, id, FILE_WRITE_ERROR);
        reply_offset(cfd, 500, 0);
        return;
    }
    sysFSStat stat;
    if (sysFsStat(destination, &stat) == 0) {
        for (unsigned i = 0; !check_existing && i < 128; ++i) {
            if (!strcmp(uploaded[i].id, id) && !strcmp(uploaded[i].path, destination) && stat.st_size == total) {
                reply_offset(cfd, 200, total);
                return;
            }
        }
        if (!replace) {
            if (!quiet) transfer_failed(group, name, id, FILE_EXISTS);
            reply_offset(cfd, 422, 0);
            return;
        }
    }
    if (query) {
        uint64_t available = sysFsStat(partial, &stat) == 0 ? stat.st_size : 0;
        reply_offset(cfd, available <= total ? 200 : 409, available);
        return;
    }

    s32 fd;
    if (sysFsOpen(partial, SYS_O_WRONLY | SYS_O_CREAT, &fd, NULL, 0) != 0) {
        transfer_failed(group, name, id, FILE_WRITE_ERROR);
        reply_offset(cfd, 500, 0);
        return;
    }
    u64 position;
    if (sysFsLseek(fd, 0, SEEK_END, &position) != 0 || position > total) {
        sysFsClose(fd);
        transfer_failed(group, name, id, FILE_WRITE_ERROR);
        reply_offset(cfd, 500, 0);
        return;
    }
    if (position != offset) {
        sysFsClose(fd);
        reply_offset(cfd, 409, position);
        return;
    }
    sysMutexLock(g_lock, 0);
    g_tx_active = 1;
    g_tx_done = offset;
    queue_touch = sys_time_get_system_time();
    g_tx_total = total;
    sysMutexUnlock(g_lock);

    uint64_t remaining = length;
    uint64_t deadline = fenix_net_deadline(HTTP_CHUNK_MS);
    int failed = 0;
    while (remaining && g_running) {
        size_t want = remaining < IO_BUF_SZ ? (size_t)remaining : IO_BUF_SZ;
        const void *data = buffer;
        ssize_t got;
        if (initial_len) {
            data = initial;
            got = initial_len;
            initial_len = 0;
        } else {
            uint64_t idle = fenix_net_deadline(HTTP_IDLE_MS);
            got = fenix_net_recv(cfd, buffer, want, idle < deadline ? idle : deadline, &g_stopping);
        }
        if (got <= 0) break;
        u64 written = 0;
        if (sysFsWrite(fd, data, (u64)got, &written) != 0 || written != (u64)got) {
            failed = 1;
            break;
        }
        position += written;
        remaining -= written;
        sysMutexLock(g_lock, 0);
        g_tx_done = position;
        queue_touch = sys_time_get_system_time();
        sysMutexUnlock(g_lock);
    }
    if (sysFsClose(fd) != 0) failed = 1;
    int complete = !failed && !remaining && position == total;
    if (complete && !finish_transfer(partial, destination, backup, replace)) { complete = 0; failed = 1; }
    sysMutexLock(g_lock, 0);
    if (complete) {
        if (replace) {
            forget_saved_path(destination);
            for (ReceivedFile *file = received_files[group].first; file; file = file->older) {
                if (file->result == FILE_SAVED && !strcmp(file->name, name)) {
                    detach_file(group, file);
                    break;
                }
            }
        }
        unsigned slot = uploaded_next++ % 128;
        snprintf(uploaded[slot].id, sizeof(uploaded[slot].id), "%s", id);
        snprintf(uploaded[slot].path, sizeof(uploaded[slot].path), "%s", destination);
        g_rx_count++;
        remember_file(group, name, id, FILE_SAVED);
        g_tx_active = 0;
    }
    else if (failed || remaining || !g_running) {
        remember_file(group, name, id, failed ? FILE_WRITE_ERROR : FILE_INTERRUPTED);
        g_tx_active = -1;
    }
    sysMutexUnlock(g_lock);
    reply_offset(cfd, failed ? 500 : remaining ? 409 : 200, position);
}

static void handle_http_client(int cfd)
{
    char hdr[8192];
    uint64_t deadline = fenix_net_deadline(HTTP_HEADER_MS);
    int hlen = 0;
    int hend = -1;
    while (g_running && hlen < (int)sizeof(hdr) - 1) {
        ssize_t n = fenix_net_recv(cfd, hdr + hlen, sizeof(hdr) - 1 - hlen, deadline, &g_stopping);
        if (n <= 0) break;
        hlen += (int)n;
        hdr[hlen] = '\0';
        char *e = strstr(hdr, "\r\n\r\n");
        if (e) {
            hend = (int)(e - hdr) + 4;
            break;
        }
    }

    if (hend < 0) return;

    char method[16] = "", uri[1024] = "";
    sscanf(hdr, "%15s %1023s", method, uri);

    if (strcasecmp(method, "GET") == 0 && (strcmp(uri, "/") == 0 || strncmp(uri, "/index", 6) == 0)) {
        char resp_hdr[256];
        size_t body_len = strlen(HTML_PAGE);
        int rlen = snprintf(resp_hdr, sizeof(resp_hdr),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/html; charset=utf-8\r\n"
            "Content-Length: %lu\r\n"
            "Connection: close\r\n\r\n",
            (unsigned long)body_len);
        send_reply(cfd, resp_hdr, (size_t)rlen);
        send_reply(cfd, HTML_PAGE, body_len);
    } else if (!strcmp(method, "GET") && !strcmp(uri, "/api/webman")) {
        reply_offset(cfd, 200, webman_state() == WM_ACTIVE);
    } else if (!strcmp(method, "POST") && !strcmp(uri, "/api/webman/action")) {
        char id[64], path[300] = {0};
        int status = 404;
        hdr[hend - 2] = 0;
        if (parse_header_ci(hdr, "X-Fenix-Id", id, sizeof(id)) && strlen(id) == 63) {
            sysMutexLock(g_lock, 0);
            if (g_tx_active > 0 || queue_active || g_file_busy) status = 409;
            else for (unsigned n = 0; n < 128; ++n) {
                if (strcmp(uploaded[n].id, id)) continue;
                snprintf(path, sizeof(path), "%s", uploaded[n].path);
                g_file_busy = true;
                break;
            }
            sysMutexUnlock(g_lock);
        }
        if (*path) {
            bool pkg = ends_with_ci(path, ".pkg");
            sysFSStat information;
            if ((pkg || ends_with_ci(path, ".iso")) && !sysFsStat(path, &information))
                status = webman_action(path, pkg) ? 200 : 503;
            if (status != 200) release_file_request();
        }
        reply_offset(cfd, status, 0);
        if (status == 200) g_running = 0;
    } else if (!strcmp(method, "POST") && !strncmp(uri, "/api/file/delete?name=", 22)) {
        char id[64], name[1024];
        hdr[hend - 2] = 0;
        url_decode(name, uri + 22, sizeof(name));
        int status = parse_header_ci(hdr, "X-Fenix-Id", id, sizeof(id)) &&
            strlen(id) == 63 && strspn(id, "0123456789abcdef") == 63
            ? delete_transfer(name, id) : 400;
        reply_offset(cfd, status, 0);
    } else if (!strcmp(method, "POST") && (!strcmp(uri, "/api/queue/start") || !strcmp(uri, "/api/queue/end"))) {
        char client[8];
        if (parse_header_ci(hdr, "X-Fenix-Queue", client, sizeof(client)) && !strcmp(client, "1")) {
            sysMutexLock(g_lock, 0);
            queue_active = !strcmp(uri, "/api/queue/start");
            if (queue_active) queue_touch = sys_time_get_system_time();
            if (!queue_active && !g_file_busy && (g_tx_active > 0 ||
                (parse_header_ci(hdr, "X-Fenix-Result", client, sizeof(client)) && !strcmp(client, "error"))))
                g_tx_active = -1;
            sysMutexUnlock(g_lock);
            reply_offset(cfd, 200, 0);
        } else reply_offset(cfd, 400, 0);
    } else if ((!strcmp(method, "PUT") || !strcmp(method, "GET")) && !strncmp(uri, "/api/file?name=", 15)) {
        hdr[hend - 2] = 0;
        sysMutexLock(g_lock, 0);
        bool available = !g_file_busy;
        if (available) g_file_busy = true;
        sysMutexUnlock(g_lock);
        if (available) {
            receive_file(cfd, uri + 15, hdr, hdr + hend, hlen - hend, http_buffer, !strcmp(method, "GET"));
            release_file_request();
        } else reply_offset(cfd, 503, 0);
    } else {
        const char *nf = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_reply(cfd, nf, strlen(nf));
    }

}

static void http_thread(void *arg)
{
    (void)arg;
    const int listener = g_http_sock;
    while (g_running && g_listening) {
        struct sockaddr_in remote;
        socklen_t size = sizeof(remote);
        int cfd = netAccept(listener, (struct sockaddr *)&remote, &size);
        if (cfd < 0) { sys_timer_usleep(25000); continue; }
        int nonblocking = 1;
        if (g_running && g_listening && !netSetSockOpt(cfd, SOL_SOCKET, SO_NBIO, &nonblocking, sizeof(nonblocking)))
            handle_http_client(cfd);
        netClose(cfd);
    }
    atomic_fetch_add(&g_http_done, 1);
    sysThreadExit(0);
}

static void udp_thread(void *arg)
{
    (void)arg;
    char buf[128];
    const int listener = g_udp_sock;
    while (g_running && g_listening) {
        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        ssize_t n = netRecvFrom(listener, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&cli, &clen);
        if (n <= 0) { sys_timer_usleep(25000); continue; }
        buf[n] = '\0';
        if (strncmp(buf, "PS3DROP?", 8) == 0) {
            char ip[sizeof(g_ip)];
            char reply[128];
            sysMutexLock(g_lock, 0);
            memcpy(ip, g_ip, sizeof(ip));
            sysMutexUnlock(g_lock);
            if (*ip) {
                int rlen = snprintf(reply, sizeof(reply), "PS3DROP http://%s:%d", ip, HTTP_PORT);
                netSendTo(listener, reply, (size_t)rlen, 0, (struct sockaddr *)&cli, clen);
            }
        }
    }
    atomic_store(&g_udp_done, 1);
    sysThreadExit(0);
}

static bool refresh_ip(void)
{
    union net_ctl_info info = {0};
    s32 network_state = NET_CTL_STATE_Disconnected;
    char current[sizeof(g_ip)] = "";
    bool known_state = netCtlGetState(&network_state) == 0;
    if ((!known_state || network_state == NET_CTL_STATE_IPObtained) &&
        !netCtlGetInfo(NET_CTL_INFO_IP_ADDRESS, &info)) {
        size_t length = strnlen(info.ip_address, sizeof(info.ip_address));
        if (length < sizeof(info.ip_address)) {
            uint32_t ip = inet_addr(info.ip_address);
            if (ip && ip != INADDR_NONE) snprintf(current, sizeof(current), "%s", info.ip_address);
        }
    }
    if (!strcmp(current, g_ip)) return false;

    sysMutexLock(g_lock, 0);
    memcpy(g_ip, current, sizeof(g_ip));
    sysMutexUnlock(g_lock);
    g_qr_size = 0;
    g_url[0] = '\0';
    if (*current) {
        snprintf(g_url, sizeof(g_url), "http://%s:%d/", current, HTTP_PORT);
        g_qr_size = qr_encode(g_url, g_qr_mod);
    }
    return true;
}

static int start_listening(void)
{
    if (g_listening) return 1;

    ensure_folder("/dev_hdd0/packages");
    ensure_folder("/dev_hdd0/PS3ISO");
    ensure_folder("/dev_hdd0/PS3_DROP");

    int hs = netSocket(AF_INET, SOCK_STREAM, 0);
    if (hs < 0) return 0;
    int yes = 1;
    netSetSockOpt(hs, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_len = sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(HTTP_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (netSetSockOpt(hs, SOL_SOCKET, SO_NBIO, &yes, sizeof(yes)) != 0 ||
        netBind(hs, (struct sockaddr *)&addr, sizeof(addr)) < 0 || netListen(hs, 8) < 0) {
        netClose(hs);
        return 0;
    }

    int us = netSocket(AF_INET, SOCK_DGRAM, 0);
    if (us >= 0) {
        netSetSockOpt(us, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        struct sockaddr_in uaddr;
        memset(&uaddr, 0, sizeof(uaddr));
        uaddr.sin_len = sizeof(uaddr);
        uaddr.sin_family = AF_INET;
        uaddr.sin_port = htons(UDP_PORT);
        uaddr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (netSetSockOpt(us, SOL_SOCKET, SO_NBIO, &yes, sizeof(yes)) != 0 ||
            netBind(us, (struct sockaddr *)&uaddr, sizeof(uaddr)) < 0) {
            netClose(us);
            us = -1;
        }
    }

    g_http_sock = hs;
    g_udp_sock = us;
    g_listening = 1;

    atomic_store(&g_http_done, 0);
    for (; g_http_count < HTTP_WORKERS; ++g_http_count) {
        if (sysThreadCreate(&g_http_tid[g_http_count], http_thread, NULL, 1000, 65536,
                            THREAD_JOINABLE, "ps3drop_http") != 0) break;
    }
    if (!g_http_count) {
        g_listening = 0;
        netClose(g_http_sock);
        if (g_udp_sock >= 0) netClose(g_udp_sock);
        g_http_sock = g_udp_sock = -1;
        return 0;
    }
    if (g_udp_sock >= 0) {
        if (sysThreadCreate(&g_udp_tid, udp_thread, NULL, 1000, 32768, THREAD_JOINABLE, "ps3drop_udp") == 0) {
            g_udp_tid_valid = 1;
        } else {
            netClose(g_udp_sock);
            g_udp_sock = -1;
        }
    }
    return 1;
}

static bool listeners_stopped(void)
{
    return atomic_load(&g_http_done) == g_http_count && (!g_udp_tid_valid || atomic_load(&g_udp_done));
}

static void join_listeners(void)
{
    for (unsigned i = 0; i < g_http_count; ++i) {
        u64 ret = 0;
        sysThreadJoin(g_http_tid[i], &ret);
    }
    g_http_count = 0;
    if (g_udp_tid_valid) {
        u64 ret = 0;
        sysThreadJoin(g_udp_tid, &ret);
        g_udp_tid_valid = 0;
    }
    if (g_http_sock >= 0) netClose(g_http_sock);
    if (g_udp_sock >= 0) netClose(g_udp_sock);
    g_http_sock = g_udp_sock = -1;
}

#define LANGUAGE_PATH "/dev_hdd0/game/PSDROP001/USRDIR/language.dat"

static void move_file_selection(bool down)
{
    sysMutexLock(g_lock, 0);
    if (selected_file) {
        ReceivedFile *next = down ? selected_file->older : selected_file->newer;
        int group = selected_group;
        for (int i = group + (down ? 1 : -1); !next && i >= 0 && i < FILE_GROUPS;
             i += down ? 1 : -1) {
            next = down ? received_files[i].first : received_files[i].last;
            if (next) group = i;
        }
        if (next) {
            selected_file = next;
            selected_group = group;
            selected_since = sys_time_get_system_time();
            file_list_revision++;
        }
    }
    sysMutexUnlock(g_lock);
}

static void handle_keys(unsigned pressed)
{
    if (update_state() != UPDATE_NONE) {
        if (pressed & 1) g_running = 0;
        else if (pressed & 8) update_retry();
        return;
    }
    if (menu == 3) {
        int state = webman_state();
        if (pressed & 1) {
            if (state == WM_DOWNLOADING) return;
            FILE *pref = fopen(WEBMAN_PREF, "wb");
            if (pref) { fputc(1, pref); fclose(pref); }
            menu = webman_back;
        } else if (pressed & 8) webman_download();
        return;
    }
    if ((menu == 2 || menu == 4) && (pressed & 8)) {
        webman_back = menu;
        menu = 3;
        return;
    }
    if (menu == 4) {
        if (pressed & (1 | 2)) menu = 0;
        return;
    }
    if (menu == 5) {
        if (pressed & 1) menu = 0;
        else if (pressed & 8) {
            delete_result = delete_transfer(delete_name, delete_id);
            menu = delete_result == 200 ? 0 : 6;
        }
        return;
    }
    if (menu == 6) {
        if (pressed & (1 | 8)) menu = 0;
        return;
    }
    if (menu == 7) {
        if (!console_handoff && (pressed & (1 | 8))) menu = 0;
        return;
    }
    if (!menu && (pressed & 128)) {
        sysMutexLock(g_lock, 0);
        if (!queue_active && !g_file_busy && g_tx_active <= 0 && selected_file && selected_file->result != FILE_EXISTS) {
            snprintf(delete_name, sizeof(delete_name), "%s", selected_file->name);
            snprintf(delete_id, sizeof(delete_id), "%s", selected_file->id);
            menu = 5;
        }
        sysMutexUnlock(g_lock);
        return;
    }
    if (!menu && (pressed & 2)) { menu = 4; return; }
    if (!menu && (pressed & (16 | 32))) {
        move_file_selection((pressed & 32) != 0);
        return;
    }
    if (!menu && (pressed & 8)) {
        char path[300] = {0};
        bool pkg = false;
        bool active = webman_state() == WM_ACTIVE;
        sysMutexLock(g_lock, 0);
        bool actionable = !queue_active && !g_file_busy && g_tx_active <= 0 && selected_file &&
            selected_file->result == FILE_SAVED && selected_group != FILE_OTHER;
        if (active && actionable) {
            pkg = selected_group == FILE_PKG;
            snprintf(path, sizeof(path), "%s/%s", file_folders[selected_group], selected_file->name);
            g_file_busy = true;
        }
        sysMutexUnlock(g_lock);
        if (actionable && !active) { webman_back = 0; menu = 3; return; }
        sysFSStat info;
        if (*path) {
            console_handoff = !sysFsStat(path, &info) && webman_action_start(path, pkg);
            if (!console_handoff) release_file_request();
            menu = 7;
        }
        return;
    }
    if (pressed & 1) { if (menu) menu = 0; else g_running = 0; }
    else if (pressed & 64) {
        turkish = !turkish;
        FILE *pref = fopen(LANGUAGE_PATH, "wb");
        if (pref) { fputc(turkish, pref); fclose(pref); }
    } else if (pressed & 4) { menu = menu == 2 ? 0 : 2; }
}

static void draw_flag(float x, float y, int tr)
{
    uint32_t red = RGBA8(210, 35, 54, 255), white = RGBA8(255, 255, 255, 255);
    uint32_t blue = RGBA8(34, 53, 112, 255);
    if (tr) {
        /* 24 x 16, with the left point of the star facing the crescent. */
        static const float star[10][2] = {
            {11.1333f, 8.0000f}, {12.5153f, 7.5510f},
            {12.5153f, 6.0979f}, {13.3694f, 7.2735f},
            {14.7514f, 6.8244f}, {13.8973f, 8.0000f},
            {14.7514f, 9.1756f}, {13.3694f, 8.7265f},
            {12.5153f, 9.9021f}, {12.5153f, 8.4490f},
        };
        const uint32_t flag_red = RGBA8(227, 10, 23, 255);
        y -= 0.5f;
        gfx_rect(x, y, 24, 16, flag_red);
        gfx_circle(x + 8, y + 8, 4, white);
        gfx_circle(x + 9, y + 8, 3.2f, flag_red);
        for (int i = 0; i < 10; ++i) {
            const float *a = star[i], *b = star[(i + 1) % 10];
            gfx_triangle(x + 197.0f / 15.0f, y + 8, x + a[0], y + a[1],
                         x + b[0], y + b[1], white);
        }
    } else {
        gfx_rect(x, y, 24, 15, blue);
        gfx_line(x + 1, y + 1, x + 23, y + 14, 2, white);
        gfx_line(x + 1, y + 14, x + 23, y + 1, 2, white);
        gfx_rect(x + 9, y, 6, 15, white);
        gfx_rect(x, y + 4.5f, 24, 6, white);
        gfx_rect(x + 10.5f, y, 3, 15, red);
        gfx_rect(x, y + 6, 24, 3, red);
    }
}

static void draw_control(float x, float center, int button, const char *label, uint32_t color)
{
    float width = gfx_button_icon(x, center - 8, button, 16);
    gfx_text(x + width + 8, gfx_text_center_y(center, 14), label, 14, 0, color, ALIGN_LEFT);
}

static void draw_download_progress(float x, float right, float center, const char *label, unsigned percent)
{
    const uint32_t green = RGBA8(132, 227, 175, 255), white = RGBA8(250, 246, 239, 255);
    char value[8];
    snprintf(value, sizeof(value), TR("%%%u","%u%%"), percent);
    float y = gfx_text_center_y(center, 17), width = right - x;
    gfx_text(x, y, label, 17, 1, white, ALIGN_LEFT);
    gfx_text(right, y, value, 17, 1, green, ALIGN_RIGHT);
    gfx_rrect(x, center + 30, width, 9, 4, RGBA8(62, 55, 72, 255));
    if (percent) gfx_rrect(x, center + 30, width * percent / 100.f, 9, 4, green);
}

static void draw_panels(bool can_delete)
{
    const uint32_t white = RGBA8(250, 246, 239, 255), accent = RGBA8(255, 174, 120, 255);
    const uint32_t mute = RGBA8(194, 186, 201, 255);
    const char *install = TR("İçerikler nasıl kurulur?","How do I install files?");
    const char *help = TR("Nasıl kullanılır?","How to use");
    const float center = 474, glyph = 16, baseline = gfx_text_center_y(center, 14);
    const float install_end = 763;
    float install_icon = install_end - gfx_text_width(install, 14, 0) - glyph - 7;
    float help_end = install_icon - 14;
    gfx_button_icon(help_end - gfx_text_width(help, 14, 0) - glyph - 7, center - glyph / 2, BTN_SQUARE, glyph);
    gfx_text(help_end, baseline, help, 14, 0, mute, ALIGN_RIGHT);
    gfx_button_icon(install_icon, center - glyph / 2, BTN_TRIANGLE, glyph);
    gfx_text(install_end, baseline, install, 14, 0, accent, ALIGN_RIGHT);
    gfx_button_icon(775, center - glyph / 2, BTN_R1, glyph);
    draw_flag(795, center - 7.5f, !turkish);
    if (can_delete) {
        gfx_button_icon(123, center - glyph / 2, BTN_L1, glyph);
        gfx_action_icon(145, center - 8, ICON_TRASH, 16, mute);
        gfx_text(166, baseline, TR("Sil","Delete"), 14, 0, mute, ALIGN_LEFT);
    }
    if (!menu) return;
    gfx_rect(0, 0, SCR_W, 450, RGBA8(10, 9, 13, 205));
    gfx_rrect(155, 123, 538, 277, 14, RGBA8(32, 30, 40, 255));
    if (menu == 7) {
        gfx_text(183, 150, TR("webMAN MOD", "webMAN MOD"), 24, 1, white, ALIGN_LEFT);
        gfx_text_fit(183, 203, 480, console_handoff ?
            TR("webMAN MOD onayi bekleniyor.", "Waiting for webMAN MOD to accept the request.") :
            TR("webMAN MOD islemi kabul etmedi.", "webMAN MOD did not accept the request."),
            17, 0, white, ALIGN_LEFT);
        if (!console_handoff) draw_control(542, 352, BTN_CIRCLE, TR("Kapat", "Close"), mute);
        return;
    }
    if (menu == 5 || menu == 6) {
        gfx_text(183, 150, menu == 5 ? TR("Dosya silinsin mi?","Delete this file?") :
            TR("Dosya silinemedi","Could not delete the file"), 24, 1, white, ALIGN_LEFT);
        gfx_text_fit(183, 203, 480, delete_name, 16, 0, white, ALIGN_LEFT);
        const char *detail = menu == 5 ? TR("Dosya PS3'ten ve listeden silinecek.",
            "The file will be removed from your PS3 and the list.") :
            delete_result == 409 ? TR("Aktarımın bitmesini bekleyin.","Wait until the transfer ends.") :
            TR("Dosyaya erişilemiyor.","The file is unavailable.");
        gfx_text_fit(183, 241, 480, detail, 14, 0, mute, ALIGN_LEFT);
        if (menu == 5) {
            gfx_button_icon(183, 352, BTN_CROSS, 15);
            gfx_text(206, 352, TR("Evet, sil","Yes, delete"), 14, 1, accent, ALIGN_LEFT);
        }
        gfx_button_icon(518, 352, BTN_CIRCLE, 15);
        gfx_text(542, 352, menu == 5 ? TR("Hayır","No") : TR("Kapat","Close"), 14, 0, mute, ALIGN_LEFT);
        return;
    }
    if (menu == 4) {
        gfx_text(183, 144, TR("İçerikler nasıl kurulur?","How do I install files?"), 24, 1, white, ALIGN_LEFT);
        gfx_text(183, 187, TR("PKG paketleri","PKG packages"), 15, 1, accent, ALIGN_LEFT);
        gfx_text_fit(183, 207, 485, TR("Oyun → Paket Yöneticisi → Paket Dosyalarını Kur",
                     "Game → Package Manager → Install Package Files"), 13, 0, white, ALIGN_LEFT);
        gfx_text_fit(183, 226, 485, TR("PS3 Sistem Depolaması'ndan paketi seçin.",
                     "Select the package from PS3 System Storage."), 13, 0, white, ALIGN_LEFT);
        gfx_text(183, 248, TR("ISO dosyaları","ISO files"), 15, 1, accent, ALIGN_LEFT);
        gfx_text_fit(183, 268, 485, TR("webMAN MOD veya uyumlu bir oyun yöneticisiyle diske takın.",
                     "Mount with webMAN MOD or a compatible game manager."), 13, 0, white, ALIGN_LEFT);
        gfx_text(183, 291, TR("Diğer dosyalar","Other files"), 15, 1, accent, ALIGN_LEFT);
        gfx_text_fit(183, 311, 485, TR("/dev_hdd0/PS3_DROP klasöründen uyumlu bir uygulamayla açın.",
                     "Open from /dev_hdd0/PS3_DROP with a compatible application."), 13, 0, white, ALIGN_LEFT);
        gfx_button_icon(183, 352, BTN_CROSS, 16);
        gfx_text(206, gfx_text_center_y(360, 14), TR("Otomatik kurulum","Automatic installation"), 14, 0, mute, ALIGN_LEFT);
        gfx_button_icon(565, 352, BTN_CIRCLE, 16);
        gfx_text(588, gfx_text_center_y(360, 14), TR("Geri","Back"), 14, 0, mute, ALIGN_LEFT);
        return;
    }
    if (menu == 3) {
        int state = webman_state();
        gfx_text(183, 145, TR("Otomatik kurulum","Automatic installation"), 24, 1, white, ALIGN_LEFT);
        if (state == WM_READY) {
            gfx_text(668, 187, TR("%100","100%"), 16, 1, RGBA8(132, 227, 175, 255), ALIGN_RIGHT);
            gfx_text(183, 187, TR("Kurulum paketi indirildi.", "Installer downloaded."), 17, 1, accent, ALIGN_LEFT);
            gfx_text_fit(183, 216, 485, TR("1. Uygulamadan çıkın. PS3 ana menüsünde Oyun → Paket Yöneticisi'ni açın.",
                                      "1. Exit the app. From the PS3 home menu, open Game → Package Manager."), 13, 0, white, ALIGN_LEFT);
            gfx_text_fit(183, 239, 485, TR("2. Paket Dosyalarını Kur → PS3 Sistem Depolaması'nı açın.",
                                      "2. Open Install Package Files → PS3 System Storage."), 13, 0, white, ALIGN_LEFT);
            gfx_text_fit(183, 262, 485, TR("   webMAN_MOD_1.47.50_Installer.pkg paketini kurun.",
                                      "   Install webMAN_MOD_1.47.50_Installer.pkg."), 13, 0, accent, ALIGN_LEFT);
            gfx_text_fit(183, 285, 485, TR("3. Oyun menüsünden webMAN MOD Installer'ı çalıştırın.",
                                      "3. Launch webMAN MOD Installer from the Game menu."), 13, 0, white, ALIGN_LEFT);
            gfx_text_fit(183, 308, 485, TR("   Full sürüm için PS3 yeniden başlayana kadar L1'i basılı tutun.",
                                      "   For Full edition, hold L1 until your PS3 restarts."), 13, 0, mute, ALIGN_LEFT);
        } else if (state == WM_DOWNLOADING) {
            draw_download_progress(183, 668, 218, TR("webMAN MOD indiriliyor","Downloading webMAN MOD"),
                                   webman_download_percent());
        } else {
            gfx_text_fit(183, 193, 485, TR("Bu işlem için webMAN MOD Full gerekiyor.",
                                  "This action requires webMAN MOD Full."), 15, 1, white, ALIGN_LEFT);
            gfx_text_fit(183, 220, 485, TR("webMAN MOD Full etkinse paketleri tek tıkla kurabilir,",
                                  "With webMAN MOD Full enabled, install packages in one click"), 15, 0, white, ALIGN_LEFT);
            gfx_text_fit(183, 241, 485, TR("ISO dosyalarını disk olarak takabilirsiniz.",
                                  "and mount ISO files as discs."), 15, 0, white, ALIGN_LEFT);
            if (state == WM_ACTIVE)
                gfx_text(183, 274, TR("webMAN MOD etkin.", "webMAN MOD is active."), 15, 1, accent, ALIGN_LEFT);
            else if (state == WM_LIMITED)
                gfx_text(183, 274, TR("Tek tıkla kurulum için webMAN MOD Full gerekir.", "One-click installation requires webMAN MOD Full."), 15, 1, accent, ALIGN_LEFT);
            else if (state == WM_FAILED)
                gfx_text(183, 274, TR("İndirme başarısız. Tekrar deneyebilirsiniz.", "Download failed. You can try again."), 15, 1, accent, ALIGN_LEFT);
            if (state == WM_ABSENT || state == WM_FAILED) {
                draw_control(183, 365, BTN_CROSS, state == WM_FAILED ? TR("Tekrar dene","Retry") :
                    TR("İndir","Download"), accent);
            }
        }
        if (state != WM_DOWNLOADING) {
            draw_control(520, 365, BTN_CIRCLE, state == WM_READY || state == WM_ACTIVE ? TR("Kapat", "Close") :
                TR("Şimdi değil", "Not now"), mute);
        }
        return;
    }
    gfx_text(183, 145, TR("Nasıl kullanılır?","How to use"), 24, 1, white, ALIGN_LEFT);
    {
        gfx_text(183, 200, TR("1. QR kodu okutun veya adresi tarayıcıda açın.",
                              "1. Scan the QR code or open the address in a browser."), 15, 0, white, ALIGN_LEFT);
        gfx_text(183, 239, TR("2. Bir veya birden fazla dosya seçip Gönder’e basın.",
                              "2. Select one or more files and press Send."), 15, 0, white, ALIGN_LEFT);
        gfx_text_fit(183, 278, 480, TR("Kesinti olursa aynı dosyayı seçerek devam edin.",
                              "If interrupted, select the same file to resume."), 15, 0, mute, ALIGN_LEFT);
        gfx_text_fit(183, 318, 480, TR("Aktarım bitince PKG kurabilir veya ISO’yu açabilirsiniz.",
                              "After a transfer, you can install a PKG or mount an ISO."), 15, 0, mute, ALIGN_LEFT);
    }
    if (menu == 2) {
        draw_control(183, 365, BTN_CROSS, TR("Otomatik kurulum","Automatic installation"), mute);
    }
    draw_control(565, 365, BTN_CIRCLE, TR("Geri","Back"), mute);
}

enum { FILE_LIST_TOP = 99, FILE_LIST_BOTTOM = 433, FILE_ROW_HEIGHT = 22,
       FILE_VISIBLE_ROWS = (FILE_LIST_BOTTOM - FILE_LIST_TOP) / FILE_ROW_HEIGHT };
typedef struct {
    char name[241];
    unsigned group;
    int result;
    bool header, focused;
} FileListRow;

/* The scroll position is updated on the drawing thread while the file list is locked. */
static unsigned snapshot_file_list(FileListRow rows[FILE_VISIBLE_ROWS], unsigned *first, unsigned *total)
{
    static unsigned top;
    unsigned selected = 0;
    *total = FILE_GROUPS;
    for (unsigned g = 0; g < FILE_GROUPS; ++g) *total += received_files[g].count;
    if (selected_file) {
        selected = selected_group + 1 + received_files[selected_group].count - selected_file->sequence;
        for (int g = 0; g < selected_group; ++g) selected += received_files[g].count;
    }
    unsigned limit = *total > FILE_VISIBLE_ROWS ? *total - FILE_VISIBLE_ROWS : 0;
    if (selected < top) top = selected;
    if (selected >= top + FILE_VISIBLE_ROWS) top = selected - FILE_VISIBLE_ROWS + 1;
    if (top > limit) top = limit;
    *first = top;

    unsigned used = 0, line = 0;
    for (unsigned g = 0; g < FILE_GROUPS && used < FILE_VISIBLE_ROWS; ++g) {
        if (line >= top) rows[used++] = (FileListRow){.group = g, .header = true};
        ++line;
        unsigned count = received_files[g].count;
        unsigned skip = top > line ? top - line : 0;
        line += count;
        if (skip >= count || used == FILE_VISIBLE_ROWS) continue;
        const ReceivedFile *file = received_files[g].first;
        unsigned position = 0;
        if ((int)g == selected_group && selected_file) {
            file = selected_file;
            position = count - file->sequence;
        } else if (skip > count / 2) {
            file = received_files[g].last;
            position = count - 1;
        }
        while (file && position < skip) { file = file->older; ++position; }
        while (file && position > skip) { file = file->newer; --position; }
        for (; file && used < FILE_VISIBLE_ROWS; file = file->older) {
            rows[used] = (FileListRow){.group = g, .result = file->result, .focused = file == selected_file};
            snprintf(rows[used++].name, sizeof(rows[0].name), "%s", file->name);
        }
    }
    return used;
}

static void draw_ui(void)
{
    int active, received, queued;
    FileListRow rows[FILE_VISIBLE_ROWS];
    unsigned counts[FILE_GROUPS], shown, first, total_rows;
    bool can_delete;
    uint64_t done, total, focus_time;
    char status[64];
    const uint32_t text = RGBA8(250, 246, 239, 255);
    const uint32_t muted = RGBA8(194, 186, 201, 255);
    const uint32_t accent = RGBA8(255, 174, 120, 255);
    const uint32_t panel = RGBA8(32, 30, 40, 255);
    const uint32_t line = RGBA8(62, 55, 72, 255);

    sysMutexLock(g_lock, 0);
    active = g_tx_active;
    received = g_rx_count;
    done = g_tx_done;
    total = g_tx_total;
    queued = queue_active;
    focus_time = selected_since;
    for (unsigned g = 0; g < FILE_GROUPS; ++g) counts[g] = received_files[g].count;
    can_delete = !queued && !g_file_busy && active <= 0 && selected_file && selected_file->result != FILE_EXISTS;
    shown = snapshot_file_list(rows, &first, &total_rows);
    sysMutexUnlock(g_lock);

    gfx_rect(0, 0, SCR_W, SCR_H, RGBA8(20, 19, 25, 255));
    if (g_fenix_logo) gfx_texture(g_fenix_logo, 22, 8, 198, 66, RGBA8(255, 255, 255, 255));
    if (!g_fenix_logo) gfx_text(28, 22, "Fenix Send to PS", 19, 1, text, ALIGN_LEFT);
    gfx_text(424, 31, TR("Ağdan Dosya Aktarımı","Transfer Files Over the Network"), 16, 1, text, ALIGN_CENTER);

    if (!g_listening || !g_qr_size) {
        snprintf(status, sizeof(status), "%s", TR("Ag bekleniyor","Waiting for network"));
    } else if (active > 0 && total != 0) {
        unsigned progress = done >= total ? 99 : (unsigned)(100.0 * (double)done / (double)total);
        snprintf(status, sizeof(status), TR("Dosya alınıyor %%%u","Receiving file %u%%"), progress);
    } else {
        snprintf(status, sizeof(status), "%s", active < 0 ? TR("Aktarım durdu","Transfer paused") : active > 0 ? TR("Dosya alınıyor","Receiving file") :
                 queued ? TR("Sıradaki dosya bekleniyor","Waiting for the next file") :
                 received ? TR("Aktarım tamamlandı","Transfer complete") : TR("Dosya bekleniyor","Waiting for files"));
    }
    gfx_rrect(607, 23, 213, 34, 10, panel);
    gfx_circle(622, 40, 3, active ? accent : RGBA8(156, 222, 180, 255));
    gfx_text_fit(634, gfx_text_center_y(40, 13), 175, status, 13, 1, text, ALIGN_LEFT);

    gfx_rrect(28, 85, 307, 352, 12, panel);
    gfx_rrect(351, 85, 469, 352, 12, panel);
    gfx_text(181, 104, TR("Telefonla okutun","Scan with your phone"), 17, 1, text, ALIGN_CENTER);
    if (g_qr_size > 0 && g_listening) {
        int cell = 212 / (g_qr_size + 8);
        int side = (g_qr_size + 8) * cell;
        int x = 181 - side / 2;
        int y = 233 - side / 2;
        gfx_rect(x, y, side, side, RGBA8(255, 255, 255, 255));
        for (int row = 0; row < g_qr_size; ++row) {
            for (int col = 0; col < g_qr_size; ++col) {
                if (g_qr_mod[row * g_qr_size + col])
                    gfx_rect(x + (col + 4) * cell, y + (row + 4) * cell, cell, cell,
                             RGBA8(20, 19, 25, 255));
            }
        }
        gfx_text(181, 343, TR("– veya –","– or –"), 11, 0, muted, ALIGN_CENTER);
        gfx_text_fit(181, 364, 278, TR("Bilgisayarınızda bu adresi açıp dosya seçin.","Open this address on your computer to send files."), 12, 0, muted, ALIGN_CENTER);
        gfx_text_fit(181, 391, 280, g_url, 15, 1, accent, ALIGN_CENTER);
    } else if (g_listener_failed) {
        gfx_text_fit(181, 233, 275, TR("Baglanti noktasi acilamadi. Tekrar deneniyor.",
            "Could not open the port. Retrying."), 13, 0, muted, ALIGN_CENTER);
    } else {
        gfx_text(181, 233, TR("Ağ bağlantısını kontrol edin.","Check the network connection."), 13, 0, muted, ALIGN_CENTER);
    }

    const char *labels[] = {TR("PKG dosyaları","PKG files"), TR("ISO dosyaları","ISO files"),
                            TR("Diğer dosyalar","Other files")};
    const float row_height = FILE_ROW_HEIGHT, top = FILE_LIST_TOP;
    const uint32_t green = RGBA8(132, 227, 175, 255), red = RGBA8(255, 145, 146, 255);
    scrolling_name = false;
    for (unsigned i = 0; i < shown; ++i) {
        const FileListRow *row = &rows[i];
        unsigned group = row->group;
        float y = top + i * row_height;
        if (row->header) {
            char count[16];
            snprintf(count, sizeof(count), "%u", counts[group]);
            gfx_rrect(367, y, 430, row_height - 1, 5, RGBA8(45, 41, 54, 255));
            gfx_text(377, y + 3, labels[group], 14, 1, text, ALIGN_LEFT);
            gfx_text_fit(555, y + 4, 190, file_folders[group], 12, 0, muted, ALIGN_LEFT);
            gfx_text(786, y + 3, count, 13, 1, accent, ALIGN_RIGHT);
            continue;
        }
        if (row->focused) gfx_rrect(367, y, 430, row_height - 1, 5, RGBA8(65, 50, 58, 255));
        const char *detail = NULL;
        uint32_t detail_color = red;
        if (row->result == FILE_SAVED) {
            gfx_action_icon(375, y + 3, ICON_CHECK, 17, green);
            if (group != FILE_OTHER) {
                detail = group == FILE_PKG ? TR("Kur","Install") : TR("Tak","Mount");
                detail_color = queued || active > 0 ? muted : accent;
                if (row->focused && !queued && active <= 0) gfx_button_icon(719, y + 4, BTN_CROSS, 15);
                else gfx_action_icon(719, y + 4, group == FILE_PKG ? ICON_INSTALL : ICON_OPEN, 15, detail_color);
            }
        } else if (row->result == FILE_INTERRUPTED) {
            gfx_action_icon(375, y + 3, ICON_PAUSE, 17, accent);
            detail = TR("Kesildi","Interrupted");
            detail_color = accent;
        } else {
            gfx_action_icon(375, y + 3, ICON_FAILED, 17, red);
            detail = row->result == FILE_EXISTS ? TR("Zaten var","Already exists") : TR("Yazılamadı","Write failed");
        }
        if (detail) gfx_text(786, y + 4, detail, 12, 1, detail_color, ALIGN_RIGHT);
        float width = detail ? 310 : 390;
        int excess = row->focused ? gfx_text_width(row->name, 13, 1) - (int)width : 0;
        if (row->focused && excess > 0 && !menu && update_state() == UPDATE_NONE) {
            float run = (excess + 3) / 36.f;
            float t = fmodf((sys_time_get_system_time() - focus_time) / 1000000.f, 2 * run + 2.4f);
            float offset = t < 1.2f ? 0.f : t < 1.2f + run ? (t - 1.2f) * 36.f :
                           t < 2.4f + run ? excess + 3.f : (2.4f + 2 * run - t) * 36.f;
            gfx_text_scroll(398, y + 4, width, row->name, 13, accent, offset);
            scrolling_name = true;
        } else {
            gfx_text_fit(398, y + 4, width, row->name, 13, row->focused,
                         row->focused ? accent : text, ALIGN_LEFT);
        }
    }
    if (total_rows > FILE_VISIBLE_ROWS) {
        float height = FILE_VISIBLE_ROWS * row_height;
        float thumb = fmaxf(18.f, height * FILE_VISIBLE_ROWS / total_rows);
        float offset = (height - thumb) * first / (total_rows - FILE_VISIBLE_ROWS);
        gfx_rrect(805, top, 5, height, 2, line);
        gfx_rrect(805, top + offset, 5, thumb, 2, accent);
    }

    gfx_line(28, 455, 820, 455, 1, line);
    gfx_button_icon(28, 466, BTN_CIRCLE, 16);
    gfx_text(51, gfx_text_center_y(474, 14), TR("Çıkış","Exit"), 14, 0, muted, ALIGN_LEFT);
    draw_panels(can_delete);
    int update = update_state();
    if (update != UPDATE_NONE) {
        gfx_rect(0, 0, SCR_W, SCR_H, RGBA8(10, 9, 13, 230));
        gfx_rrect(118, 106, 610, 300, 14, panel);
        const char *heading = update == UPDATE_CHECKING
            ? TR("Güncelleme kontrol ediliyor","Checking for updates")
            : TR("Güncelleme gerekiyor","Update required");
        gfx_text(148, 130, heading, 24, 1, text, ALIGN_LEFT);
        if (update == UPDATE_CHECKING) {
            unsigned step = (unsigned)(sys_time_get_system_time() / 100000 % 12);
            for (unsigned i = 0; i < 12; ++i) {
                float angle = i * (6.2831853f / 12.f);
                uint32_t color = WITH_ALPHA(accent, 255 - 18 * ((step + 12 - i) % 12));
                gfx_circle(424 + 25 * cosf(angle), 247 + 25 * sinf(angle), 3, color);
            }
        } else if (update == UPDATE_FETCHING) {
            draw_download_progress(148, 688, 198, TR("Güncelleme indiriliyor","Downloading update"),
                                   update_percent());
        } else if (update == UPDATE_FAILED) {
            gfx_text(148, 192, TR("Güncelleme indirilemedi.","Could not download the update."), 17, 1, accent, ALIGN_LEFT);
            draw_control(150, 375, BTN_CROSS,  TR("Tekrar dene","Try again"), text);
        } else if (update == UPDATE_READY) {
            gfx_text(688, 183, TR("%100","100%"), 16, 1, RGBA8(132, 227, 175, 255), ALIGN_RIGHT);
            gfx_text(148, 183, TR("Paket indirildi.","Package downloaded."), 17, 1, accent, ALIGN_LEFT);
            gfx_text(148, 217, update_package(), 15, 1, text, ALIGN_LEFT);
            gfx_text_fit(148, 248, 550, TR("XMB → Oyun → Paket Yöneticisi → Paket Dosyalarını Kur",
                "XMB → Game → Package Manager → Install Package Files"), 14, 0, muted, ALIGN_LEFT);
            gfx_text_fit(148, 276, 550, TR("PS3 Sistem Depolaması'nı açın ve yukarıdaki paketi kurun.",
                "Open PS3 System Storage and install the package above."), 14, 0, muted, ALIGN_LEFT);
        } else if (update == UPDATE_HANDOFF) {
            gfx_text(148, 192, TR("Kurulum XMB'ye aktarılıyor.","Sending installation to XMB."), 17, 1, accent, ALIGN_LEFT);
        }
        draw_control(575, 375, BTN_CIRCLE,  TR("Çıkış","Exit"), muted);
    }
}

/* Watch only startup. Never time out an active file transfer. */
static atomic_uint boot_step;
static atomic_int boot_done;
static void boot_write(const char *stage, int flags)
{
    int fd;
    if (!sysFsOpen("/dev_hdd0/game/PSDROP001/USRDIR/boot.log",
                   SYS_O_WRONLY | SYS_O_CREAT | flags, &fd, NULL, 0)) {
        u64 written;
        sysFsWrite(fd, stage, strlen(stage), &written);
        sysFsWrite(fd, "\n", 1, &written);
        sysFsClose(fd);
    }
}

void boot_mark(const char *stage)
{
    unsigned previous = atomic_fetch_add(&boot_step, 1);
    boot_write(stage, previous ? SYS_O_APPEND : SYS_O_TRUNC);
}

static void boot_guard(void *arg)
{
    (void)arg;
    unsigned last = 0, idle = 0;
    while (!atomic_load(&boot_done)) {
        sys_timer_usleep(250000);
        unsigned step = atomic_load(&boot_step);
        if (step != last) { last = step; idle = 0; continue; }
        if (++idle >= 60 && !atomic_load(&boot_done)) {
            /* Skip the graphics atexit handler, which may itself wait on a failed flip. */
            _exit(EXIT_FAILURE);
        }
    }
    sysThreadExit(0);
}

static bool net_ready, ctl_loaded, ctl_ready;
static bool init_network(void)
{
    /* PSL1GHT netInitialize/netDeinitialize own SYSMODULE_NET. */
    if (!net_ready) net_ready = netInitialize() == 0;
    if (net_ready && !ctl_loaded) ctl_loaded = sysModuleLoad(SYSMODULE_NETCTL) == 0;
    if (ctl_loaded && !ctl_ready) ctl_ready = netCtlInit() == 0;
    return ctl_ready;
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    sysModuleLoad(SYSMODULE_FS);
    boot_mark("00 main " FENIX_SEND_VERSION);
    sys_ppu_thread_t guard;
    if (sysThreadCreate(&guard, boot_guard, NULL, 900, 32768, 0, "fenix_boot"))
        boot_mark("guard unavailable");
    sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, sys_cb, NULL);
    boot_mark("01 mutex");

    sys_mutex_attr_t mattr;
    sysMutexAttrInitialize(mattr);
    if (sysMutexCreate(&g_lock, &mattr) != 0) { boot_mark("mutex failed"); _exit(EXIT_FAILURE); }

    if (!gfx_init("/dev_hdd0/game/PSDROP001/USRDIR/fonts/AtkinsonHyperlegible-Regular.ttf",
             "/dev_hdd0/game/PSDROP001/USRDIR/fonts/AtkinsonHyperlegible-Bold.ttf")) {
        boot_mark("graphics failed");
        _exit(EXIT_FAILURE);
    }

    boot_mark("11 logo");
    _Static_assert(sizeof(FENIX_LOGO) == 216 * 72 * 4, "unexpected logo size");
    g_fenix_logo = gfx_create_rgba(216, 72, FENIX_LOGO);
    boot_mark("12 language");
    s32 language = 0;
    sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_LANG, &language);
    turkish = language == SYSUTIL_LANG_TURKISH;
    FILE *pref = fopen(LANGUAGE_PATH, "rb");
    if (pref) { int c = fgetc(pref); if (c == 0 || c == 1) turkish = c; fclose(pref); }

    bool install_tried = false;
    sysFSStat offer;
    webman_prompted = sysFsStat(WEBMAN_PREF, &offer) == 0;

    for (unsigned i = 0; i < 2 && g_running; ++i) {
        boot_mark(i ? "14 second UI" : "13 first UI");
        gfx_begin_frame();
        draw_ui();
        gfx_end_frame();
        sysUtilCheckCallback();
    }
    boot_mark("15 network");
    bool probe_started = false;
    bool check_started_once = false;
    if (g_running && init_network()) {
        boot_mark("16 address");
        refresh_ip();
        boot_mark("17 webMAN");
        webman_start();
        probe_started = true;
    }
    if (!g_qr_size) update_allow_offline();
    uint64_t check_started = sys_time_get_system_time();
    unsigned online_frames = 0;

    padInfo padinfo;
    padData paddata;
    unsigned previous = 0;
    bool update_ui_logged = false;
    int visible[13] = {-1};
    uint64_t last_frame = 0;
    uint64_t next_network_check = 0;

    while (g_running) {
        sysUtilCheckCallback();
        if (!g_running) break;
        uint64_t now = sys_time_get_system_time();
        if (now - check_started > 7000000) update_allow_offline();
        if (!check_started_once && update_state() == UPDATE_CHECKING &&
            probe_started && webman_stopped()) {
            check_started_once = true;
            boot_mark("18 update");
            update_start();
        }
        int update = update_state();
        bool network_changed = false;
        if (update == UPDATE_NONE && now >= next_network_check) {
            next_network_check = now + 2000000;
            if (init_network()) {
                if (!probe_started) { webman_start(); probe_started = true; }
                network_changed = refresh_ip();
            }
            if (!online_frames) boot_mark("19 listeners");
            bool failed = g_qr_size > 0 && !g_listening && !start_listening();
            network_changed |= failed != g_listener_failed;
            g_listener_failed = failed;
        }
        if (update == UPDATE_READY && webman_state() == WM_ACTIVE && !install_tried) {
            install_tried = true;
            update_install();
        }
        if (update_state() == UPDATE_HANDOFF && update_handoff_accepted()) { g_running = 0; break; }
        if (console_handoff) {
            int action = webman_action_state();
            if (action == WM_ACTION_ACCEPTED) { g_running = 0; break; }
            if (action == WM_ACTION_FAILED) {
                console_handoff = false;
                release_file_request();
            }
        }
        if (update == UPDATE_NONE && !webman_prompted && webman_state() != WM_CHECKING && menu == 0) {
            webman_prompted = 1;
            if (webman_state() == WM_ABSENT) { webman_back = 0; menu = 3; }
        }

        memset(&padinfo, 0, sizeof(padinfo));
        ioPadGetInfo(&padinfo);
        for (int i = 0; i < MAX_PADS; i++) {
            if (padinfo.status[i]) {
                if (ioPadGetData(i, &paddata) != 0 || paddata.len == 0) break;
                unsigned keys = (paddata.BTN_CIRCLE ? 1 : 0) | (paddata.BTN_TRIANGLE ? 2 : 0) |
                    (paddata.BTN_SQUARE ? 4 : 0) | (paddata.BTN_CROSS ? 8 : 0) |
                    (paddata.BTN_UP ? 16 : 0) | (paddata.BTN_DOWN ? 32 : 0) | (paddata.BTN_R1 ? 64 : 0) |
                    (paddata.BTN_L1 ? 128 : 0);
                handle_keys(keys & ~previous);
                previous = keys;
                break;
            }
        }
        if (!g_running) break;

        int state[13] = {menu, 0, turkish, webman_state(), 0, 0, 0, update_state(), (int)update_percent()};
        if (menu == 3 && state[3] == WM_DOWNLOADING) state[11] = (int)webman_download_percent();
        state[12] = console_handoff;
        sysMutexLock(g_lock, 0);
        if (!g_file_busy && (queue_active || g_tx_active > 0) && sys_time_get_system_time() - queue_touch > 45000000) {
            queue_active = 0; g_tx_active = -1;
        }
        state[1] = g_rx_count;
        state[9] = (int)file_list_revision;
        state[4] = g_tx_active;
        state[6] = queue_active;
        state[5] = g_tx_active > 0 && g_tx_total ?
            (int)(100.0 * (double)g_tx_done / (double)g_tx_total) : !!g_rx_count;
        sysMutexUnlock(g_lock);
        now = sys_time_get_system_time();
        if (state[7] == UPDATE_CHECKING) state[10] = (int)(now / 100000 % 12);
        if ((update == UPDATE_NONE && online_frames < 2) || network_changed ||
            memcmp(state, visible, sizeof(state)) || now - last_frame >= (scrolling_name ? 33333 : 1000000)) {
            if (!online_frames && update == UPDATE_NONE) boot_mark("20 receiver UI");
            gfx_begin_frame();
            draw_ui();
            gfx_end_frame();
            /* Downloads and installation prompts can last much longer than 15 seconds. */
            if (update != UPDATE_NONE && update != UPDATE_CHECKING) {
                if (!update_ui_logged) {
                    boot_mark("19 update UI ready");
                    update_ui_logged = true;
                } else {
                    atomic_fetch_add(&boot_step, 1);
                }
            }
            if (update == UPDATE_NONE && online_frames < 2 && ++online_frames == 2) {
                boot_mark(g_listening ? "21 ready" : "21 ready offline");
                atomic_store(&boot_done, 1);
            }
            memcpy(visible, state, sizeof(state));
            last_frame = now;
        }
        sys_timer_usleep(16000);
    }

    atomic_store(&boot_done, 1);
    g_stopping = 1;
    g_listening = 0;
    update_cancel();
    webman_cancel();
    uint64_t exit_deadline = fenix_net_deadline(650);
    while (!listeners_stopped() || !update_stopped() || !webman_stopped()) {
        /* The system resolver can outlive our sockets. Let process teardown reclaim it. */
        if (sys_time_get_system_time() >= exit_deadline) _exit(EXIT_SUCCESS);
        sys_timer_usleep(5000);
    }
    join_listeners();
    update_stop();
    webman_stop();
    for (int group = 0; group < FILE_GROUPS; ++group) {
        ReceivedFile *file = received_files[group].first;
        while (file) {
            ReceivedFile *older = file->older;
            free(file);
            file = older;
        }
    }
    if (g_fenix_logo) gfx_free_texture(g_fenix_logo);
    gfx_shutdown();
    sysMutexDestroy(g_lock);
    if (ctl_ready) netCtlTerm();
    if (ctl_loaded) sysModuleUnload(SYSMODULE_NETCTL);
    if (net_ready) netDeinitialize();
    sysModuleUnload(SYSMODULE_FS);
    return 0;
}
