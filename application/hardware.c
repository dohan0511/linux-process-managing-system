#include "hardware.h"

// 현재 선택된 worker 프로세스의 인덱스
static int selected_worker = 0;

// 현재 LCD 화면 표시 모드
static DisplayMode display_mode = STATUS_MODE;

// 다음 프로세스 선택
void select_next_worker(const Worker *workers)
{
    selected_worker =
        (selected_worker + 1) % WORKER_COUNT;

    watchdog_log("[Watchdog] Selected worker: %s\n",
           workers[selected_worker].name);
}

// 이전 프로세스 선택
void select_previous_worker(const Worker *workers)
{
    selected_worker =
        (selected_worker + WORKER_COUNT - 1) % WORKER_COUNT;

    watchdog_log("[Watchdog] Selected worker: %s\n",
           workers[selected_worker].name);
}

// 현재 선택된 프로세스의 수동 복구 요청
void recover_selected_worker(Worker *workers)
{
    request_manual_recovery(&workers[selected_worker]);
}

// LCD 화면 표시 모드 전환
void toggle_display_mode(void)
{
    if (display_mode == STATUS_MODE)
    {
        display_mode = LOG_MODE;
    }
    else
    {
        display_mode = STATUS_MODE;
    }

    watchdog_log("[Watchdog] Display mode: %s\n",
           display_mode == STATUS_MODE ?
           "STATUS_MODE" : "LOG_MODE");
}
