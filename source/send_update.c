#include "send_update.h"
#include "ps3_github_https.h"
#include "sha256.h"
#include "text.h"
#include "webman.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/thread.h>
#include <lv2/sysfs.h>

#define UPDATE_PATH "/dev_hdd0/packages/Fenix-Send-to-PS-PS3-Update.pkg"
#define UPDATE_PART UPDATE_PATH ".part"
#define RELEASE_ROOT "https://github.com/rhntn/FenixSendToPS/releases/download/"
static const char manifest_url[] =
    "https://raw.githubusercontent.com/rhntn/FenixSendToPS/main/update.txt";
static atomic_int state, ending;
static atomic_int worker_done = 1;
static atomic_uint bytes_done;
static unsigned package_size;
static char asset[FENIX_URL_CAPACITY];
static uint8_t expected[32];
static sys_ppu_thread_t thread;
static bool joinable;

static int hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static bool version(const char *s, unsigned out[2])
{
    if (strlen(s) != 5 || s[2] != '.') return false;
    for (unsigned i = 0; i < 2; ++i) {
        const char *digits = s + 3 * i;
        if (digits[0] < '0' || digits[0] > '9' || digits[1] < '0' || digits[1] > '9') return false;
        out[i] = 10 * (unsigned)(digits[0] - '0') + (unsigned)(digits[1] - '0');
    }
    return true;
}

static bool read_manifest(char *manifest)
{
    char *cursor = NULL;
    char *header = strtok_r(manifest, "\r\n", &cursor);
    char *ver = strtok_r(NULL, "\r\n", &cursor);
    char *pkg = strtok_r(NULL, "\r\n", &cursor);
    char *size = strtok_r(NULL, "\r\n", &cursor);
    char *sha = strtok_r(NULL, "\r\n", &cursor);
    if (!header || strcmp(header, "FENIX-UPDATE-2") || !ver || strncmp(ver, "version=", 8) ||
        !pkg || strncmp(pkg, "pkg=", 4) || !size || strncmp(size, "size=", 5) ||
        !sha || strncmp(sha, "sha256=", 7) || strlen(sha + 7) != 64 ||
        strtok_r(NULL, "\r\n", &cursor)) return false;
    unsigned current[2], remote[2];
    if (!version(FENIX_SEND_VERSION, current) || !version(ver + 8, remote)) return false;
    unsigned i = 0;
    while (i < 2 && current[i] == remote[i]) ++i;
    if (i == 2 || remote[i] < current[i]) return false;
    int n = snprintf(asset, sizeof(asset), RELEASE_ROOT "%s/Fenix-Send-to-PS-PS3-%s.pkg", ver + 8, ver + 8);
    if (n <= 0 || n >= (int)sizeof(asset) || strcmp(asset, pkg + 4)) return false;
    unsigned length = 0;
    const char *p = size + 5;
    if (!*p) return false;
    for (; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        length = 10 * length + (unsigned)(*p - '0');
        if (length > 64 * 1024 * 1024) return false;
    }
    if (length < 128) return false;
    package_size = length;
    for (unsigned j = 0; j < 32; ++j) {
        int hi = hex(sha[7 + j * 2]), lo = hex(sha[8 + j * 2]);
        if (hi < 0 || lo < 0) return false;
        expected[j] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

static bool fetch_manifest(void)
{
    FenixGitHubResponse response = {0};
    bool valid = false;
    if (!fenix_github_get(fenix_text(manifest_url), NULL, NULL, &ending, &response) &&
        response.status == 200 && response.length > 0 && response.length < 1024) {
        char manifest[1024];
        size_t pos = 0;
        while (pos < response.length && !atomic_load(&ending)) {
            size_t got = 0;
            if (fenix_github_read(&response, (uint8_t *)manifest + pos, sizeof(manifest) - 1 - pos, &got) || !got) break;
            pos += got;
        }
        manifest[pos] = 0;
        valid = pos == response.length && !memchr(manifest, 0, pos) && read_manifest(manifest);
    }
    fenix_github_close(&response);
    return valid;
}

static bool save_package(FenixGitHubResponse *response)
{
    if (response->status != 200 || response->length != package_size) return false;
    sysFSStat info;
    if (sysFsStat("/dev_hdd0/packages", &info) != 0) sysFsMkdir("/dev_hdd0/packages", 0755);
    FILE *file = fopen(UPDATE_PART, "wb");
    if (!file) return false;
    FenixSha256 hash;
    fenix_sha256_init(&hash);
    unsigned written = 0;
    const uint8_t magic[] = {0x7f, 'P', 'K', 'G'};
    while (written < package_size && !atomic_load(&ending)) {
        uint8_t buffer[8192];
        size_t got = 0;
        if (fenix_github_read(response, buffer, sizeof(buffer), &got) || !got || got > package_size - written ||
            (written < sizeof(magic) && memcmp(buffer, magic + written,
                got < sizeof(magic) - written ? got : sizeof(magic) - written)) ||
            fwrite(buffer, 1, got, file) != got) break;
        fenix_sha256_update(&hash, (FenixBytes){buffer, got});
        written += got;
        atomic_store(&bytes_done, written);
    }
    uint8_t actual[32];
    fenix_sha256_finish(&hash, actual);
    bool closed = fclose(file) == 0;
    bool ok = closed && written == package_size && !memcmp(actual, expected, sizeof(actual)) &&
              rename(UPDATE_PART, UPDATE_PATH) == 0;
    if (!ok) sysFsUnlink(UPDATE_PART);
    return ok;
}

static bool fetch_package(void)
{
    char address[FENIX_URL_CAPACITY];
    memcpy(address, asset, sizeof(address));
    for (unsigned i = 0; i < 8 && !atomic_load(&ending); ++i) {
        FenixGitHubResponse response = {0};
        int error = fenix_github_get(fenix_text(address), NULL, NULL, &ending, &response);
        if (!error && response.status >= 300 && response.status < 400) {
            char location[FENIX_URL_CAPACITY];
            uint8_t next[FENIX_URL_CAPACITY] = {0};
            FenixHttpUri parsed;
            bool ok = fenix_github_header(&response, "Location", location, sizeof(location)) &&
                fenix_download_redirect(fenix_text(address), fenix_text(location), next) &&
                fenix_http_uri(fenix_text((char *)next), &parsed) && parsed.secure && parsed.port == 443 &&
                !strcmp(parsed.host, "release-assets.githubusercontent.com");
            fenix_github_close(&response);
            if (!ok) return false;
            memcpy(address, next, sizeof(address));
            continue;
        }
        bool ok = !error && save_package(&response);
        fenix_github_close(&response);
        return ok;
    }
    return false;
}

static void worker(void *retry)
{
    bool download = retry != NULL;
    if (!retry) {
        bool newer = fetch_manifest();
        int checking = UPDATE_CHECKING;
        download = atomic_compare_exchange_strong(&state, &checking, newer ? UPDATE_FETCHING : UPDATE_NONE) && newer;
    }
    if (download) atomic_store(&state, fetch_package() ? UPDATE_READY : UPDATE_FAILED);
    atomic_store(&worker_done, 1);
    sysThreadExit(0);
}

static void finish(void)
{
    if (joinable) {
        u64 result;
        sysThreadJoin(thread, &result);
        joinable = false;
    }
}
static void start(bool retry)
{
    atomic_store(&worker_done, 0);
    joinable = !sysThreadCreate(&thread, worker, retry ? (void *)1 : NULL, 1500, 0x18000, THREAD_JOINABLE, "fenix_update");
    if (!joinable) {
        atomic_store(&state, retry ? UPDATE_FAILED : UPDATE_NONE);
        atomic_store(&worker_done, 1);
    }
}

void update_start(void) { start(false); }

void update_allow_offline(void)
{
    int checking = UPDATE_CHECKING;
    atomic_compare_exchange_strong(&state, &checking, UPDATE_NONE);
}
void update_retry(void)
{
    if (update_state() != UPDATE_FAILED) return;
    finish();
    atomic_store(&bytes_done, 0);
    atomic_store(&state, UPDATE_FETCHING);
    start(true);
}
int update_state(void) { return atomic_load(&state); }
unsigned update_percent(void)
{
    int current = update_state();
    if (current == UPDATE_READY || current == UPDATE_HANDOFF) return 100;
    if (current != UPDATE_FETCHING) return 0;
    unsigned written = atomic_load(&bytes_done);
    return written >= package_size ? 99 : (unsigned)(100ULL * written / package_size);
}
const char *update_package(void) { return "Fenix-Send-to-PS-PS3-Update.pkg"; }
void update_install(void)
{
    if (update_state() == UPDATE_READY && webman_action_start(UPDATE_PATH, true))
        atomic_store(&state, UPDATE_HANDOFF);
}

bool update_handoff_accepted(void)
{
    int action = webman_action_state();
    if (action == WM_ACTION_FAILED) atomic_store(&state, UPDATE_READY);
    return action == WM_ACTION_ACCEPTED;
}

void update_cancel(void) { atomic_store(&ending, 1); }
bool update_stopped(void) { return atomic_load(&worker_done) != 0; }
void update_stop(void) { finish(); }
