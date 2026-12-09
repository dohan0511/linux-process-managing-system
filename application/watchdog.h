#ifndef WATCHDOG_H
#define WATCHDOG_H

#include <sys/types.h>
#include <time.h>

#define WORKER_COUNT 3    // 감시 대상 worker 프로세스 수
#define MAX_FAILURES 3    // 자동 복구 제한 기준(3회)

// 프로세스 상태 정의
typedef enum {
    RUNNING,        // 정상 실행 중
    FAILED,         // 장애 발생
    RECOVERING,     // 복구 대기 또는 복구 진행 중
    LOCKED          // 반복 장애로 인해 복구 제한 상태
} WorkerState;

// 개별 프로세스 관리 구조체
typedef struct {
    const char *name;
    const char *path;
    pid_t pid;
    WorkerState state;

    int recovery_count;
    time_t recovery_time;

    // 반복 장애 관리
    time_t failure_times[MAX_FAILURES];
    int failure_count;
    int total_failure_count;

    // 수동 복구 요청 여부
    int manual_recovery;

    // 프로세스 실행 성공 확인
    int ready_fd;
    time_t startup_deadline;

    // 누적 복구 성공 횟수
    int recovery_success_count;

    // 최초 실행과 복구 실행 구분
    int restart_pending;
} Worker;

// Watchdog 이벤트 로그 기록
void watchdog_log(const char *format, ...);

// 선택한 프로세스의 수동 복구 요청
void request_manual_recovery(Worker *worker);

// 프로세스 상태를 문자열로 변환
const char *get_state_string(WorkerState state);

#endif
