#pragma once
#include <stdbool.h>
enum { WM_CHECKING, WM_ABSENT, WM_ACTIVE, WM_DOWNLOADING, WM_READY, WM_FAILED, WM_LIMITED };
enum { WM_ACTION_IDLE, WM_ACTION_WAITING, WM_ACTION_ACCEPTED, WM_ACTION_FAILED };
void webman_start(void);
void webman_download(void);
int webman_state(void);
unsigned webman_download_percent(void);
void webman_cancel(void);
bool webman_stopped(void);
void webman_stop(void);
bool webman_action(const char *path, bool package);
bool webman_action_start(const char *path, bool package);
int webman_action_state(void);
