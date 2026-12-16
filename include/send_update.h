#pragma once
#include <stdint.h>
#define FENIX_SEND_VERSION "01.09"
enum { UPDATE_CHECKING, UPDATE_NONE, UPDATE_FETCHING, UPDATE_READY, UPDATE_FAILED, UPDATE_HANDOFF };
void update_start(void);
void update_allow_offline(void);
void update_retry(void);
void update_stop(void);
int update_state(void);
unsigned update_percent(void);
const char *update_package(void);
void update_install(void);
