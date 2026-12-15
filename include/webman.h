#pragma once
#include <stdbool.h>
enum { WM_CHECKING, WM_ABSENT, WM_ACTIVE, WM_DOWNLOADING, WM_READY, WM_FAILED, WM_LIMITED };
void webman_start(void);
void webman_download(void);
int webman_state(void);
unsigned webman_download_percent(void);
void webman_stop(void);
bool webman_action(const char *path, bool package);
