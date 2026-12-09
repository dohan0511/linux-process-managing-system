#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <errno.h>
#include <time.h>
#include <poll.h>
#include <string.h>
#include <fcntl.h>
#include <stdarg.h>

#define WORKER_COUNT 3    // 감시 대상 worker 프로세스 수
#define CHECK_INTERVAL 1  // 감시 주기(1초)
#define RECOVERY_DELAY 3  // 자동 복구 대기 시간(3초)
#define FAILURE_WINDOW 60 // 반복 장애 판단 범위(60초)
#define MAX_FAILURES 3    // 자동 복구 제한 기준(3회)
#define STARTUP_TIMEOUT 5 // 시작 시간 제한(5초)
#define READY_SIGNAL 'R'  // worker 프로세스가 준비 완료를 알리는 신호
#define WATCHDOG_LOG_PATH "../logs/watchdog.log"  // watchdog 로그 파일 경로
// LCD1602 화면 규격
#define LCD_COLS 16
#define LCD_ROWS 2
#define LCD_LINE_SIZE (LCD_COLS + 1)
#define LCD_BUFFER_SIZE (LCD_COLS * LCD_ROWS + 2)

// 프로세스 상태 정의
typedef enum {
    RUNNING,        // 정상 실행 중
    FAILED,         // 장애 발생
    RECOVERING,     // 복구 대기 또는 복구 진행 중
    LOCKED          // 반복 장애로 인해 복구 제한 상태
} WorkerState;

// LCD 화면 표시 모드
typedef enum {
    STATUS_MODE,
    LOG_MODE
} DisplayMode;

// 개별 프로세스 관리 구조체
typedef struct {
    const char *name;
    const char *path;
    pid_t pid;
    WorkerState state;

    int recovery_count;
    time_t recovery_time;

    // 반복 장애 관리
    time_t failure_times[MAX_FAILURES];   // 최근 장애 발생 시각 저장
    int failure_count;                    // 최근 60초 이내 장애 횟수 관리
    int total_failure_count;              // 전체 누적 장애 횟수 관리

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

// 감시 대상 프로세스 초기화
static Worker workers[WORKER_COUNT] = {
    {
        .name = "worker1",
        .path = "./worker1",
        .pid = -1,
        .state = FAILED,
        .ready_fd = -1
    },
    {
        .name = "worker2",
        .path = "./worker2",
        .pid = -1,
        .state = FAILED,
        .ready_fd = -1
    },
    {
        .name = "worker3",
        .path = "./worker3",
        .pid = -1,
        .state = FAILED,
        .ready_fd = -1
    }
};

// watchdog 실행 상태
static volatile sig_atomic_t running = 1;

// 현재 선택된 worker 프로세스의 인덱스
static int selected_worker = 0;

// 현재 LCD 화면 표시 모드
static DisplayMode display_mode = STATUS_MODE;

// Watchdog 이벤트 로그 기록
void watchdog_log(const char *format, ...)
{
    FILE *log_file;
    va_list args;
    time_t now;
    struct tm *time_info;
    char time_str[32];

    // 기존 터미널 출력 유지
    va_start(args, format);
    vprintf(format, args);
    va_end(args);

    fflush(stdout);

    // 현재 날짜 및 시간 확인
    now = time(NULL);
    time_info = localtime(&now);

    if (time_info == NULL)
        return;

    if (strftime(time_str, sizeof(time_str),
                 "%Y-%m-%d %H:%M:%S",
                 time_info) == 0)
        return;

    // 이벤트 로그 파일 열기
    log_file = fopen(WATCHDOG_LOG_PATH, "a");

    if (log_file == NULL) {
        perror("Failed to open watchdog.log");
        return;
    }

    // 날짜 및 시간 기록
    fprintf(log_file, "[%s] ", time_str);

    // 이벤트 내용 기록
    va_start(args, format);
    vfprintf(log_file, format, args);
    va_end(args);

    // 로그 파일 닫기
    if (fclose(log_file) == EOF)
        perror("Failed to close watchdog.log");
}

// 종료 시그널 처리
void signal_handler(int sig)
{
    (void)sig;
    running = 0;
}

// 단조 증가 시간을 초 단위로 반환
time_t get_current_time(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) == -1)
    {
        perror("clock_gettime failed");
        exit(EXIT_FAILURE);
    }

    return ts.tv_sec;
}

// 최근 60초 범위를 벗어난 장애 이력 제거
void prune_failure_history(Worker *worker, time_t now)
{
    int i;
    int valid_count = 0;

    for (i = 0; i < worker->failure_count; i++) {
        if (now - worker->failure_times[i] <= FAILURE_WINDOW) {
            worker->failure_times[valid_count] =
                worker->failure_times[i];

            valid_count++;
        }
    }

    worker->failure_count = valid_count;
}

// 장애 발생 시각 및 누적 장애 횟수 기록
void record_failure(Worker *worker)
{
    time_t now = get_current_time();

    // 오래된 장애 이력 제거
    prune_failure_history(worker, now);

    // 최근 장애 발생 시각 저장
    if (worker->failure_count < MAX_FAILURES) {
        worker->failure_times[worker->failure_count] = now;
        worker->failure_count++;
    }

    // 전체 누적 장애 횟수 증가
    worker->total_failure_count++;

    watchdog_log("[Watchdog] %s failures in last %d seconds: %d/%d\n",
           worker->name,
           FAILURE_WINDOW,
           worker->failure_count,
           MAX_FAILURES);

    watchdog_log("[Watchdog] %s total failures: %d\n",
           worker->name,
           worker->total_failure_count);
}

// 프로세스 실행 및 성공 확인용 파이프 생성
pid_t start_worker(Worker *worker)
{
    int pipe_fd[2];
    int flags;
    pid_t pid;
    char fd_arg[32];

    // 실행 성공 확인용 파이프 생성
    if (pipe(pipe_fd) < 0) {
        perror("pipe failed");
        return -1;
    }

    // 파이프 읽기 부분을 비차단 방식으로 설정
    flags = fcntl(pipe_fd[0], F_GETFL);

    if (flags < 0 ||
        fcntl(pipe_fd[0], F_SETFL,
              flags | O_NONBLOCK) < 0) {
        perror("fcntl failed");

        close(pipe_fd[0]);
        close(pipe_fd[1]);

        return -1;
    }

    // 다른 worker 실행 시 읽기 FD 상속 방지
    if (fcntl(pipe_fd[0], F_SETFD, FD_CLOEXEC) < 0) {
        perror("fcntl FD_CLOEXEC failed");

        close(pipe_fd[0]);
        close(pipe_fd[1]);

        return -1;
    }

    // 자식 프로세스 생성
    pid = fork();

    if (pid < 0) {
        perror("fork failed");

        close(pipe_fd[0]);
        close(pipe_fd[1]);

        return -1;
    }

    if (pid == 0) {
        // 자식 프로세스는 쓰기 부분만 사용
        close(pipe_fd[0]);

        // 파이프 번호를 실행 인자로 전달
        snprintf(fd_arg, sizeof(fd_arg),
                 "%d", pipe_fd[1]);

        execl(worker->path,
              worker->name,
              fd_arg,
              (char *)NULL);

        perror("exec failed");

        close(pipe_fd[1]);
        _exit(EXIT_FAILURE);
    }

    // 부모 프로세스는 읽기 부분만 사용
    close(pipe_fd[1]);

    worker->ready_fd = pipe_fd[0];

    worker->startup_deadline =
        get_current_time() + STARTUP_TIMEOUT;

    watchdog_log("[Watchdog] %s launched (PID: %d)\n",
           worker->name, pid);

    return pid;
}

// 실행 성공 확인용 파이프 정리
void close_ready_pipe(Worker *worker)
{
    if (worker->ready_fd >= 0) {
        close(worker->ready_fd);
        worker->ready_fd = -1;
    }

    worker->startup_deadline = 0;
}

// worker 실행 성공 신호 확인
int check_ready_signal(Worker *worker)
{
    char signal;
    ssize_t result;

    if (worker->ready_fd < 0)
        return -1;

    // 파이프에서 실행 성공 신호 읽기
    result = read(worker->ready_fd, &signal, 1);

    if (result == 1) {
        if (signal == READY_SIGNAL)
            return 1;

        return -1;
    }

    // 신호 없이 파이프가 닫힌 경우
    if (result == 0)
        return -1;

    // 아직 신호가 도착하지 않은 경우
    if (errno == EAGAIN ||
        errno == EWOULDBLOCK ||
        errno == EINTR) {
        return 0;
    }

    perror("Ready signal read failed");

    return -1;
}

// 장애 발생 처리 및 자동 복구 예약
void schedule_recovery(Worker *worker)
{
    close_ready_pipe(worker);

    worker->pid = -1;
    worker->state = FAILED;
    worker->manual_recovery = 0;
    worker->restart_pending = 0;

    watchdog_log("[Watchdog] %s state: FAILED\n",
           worker->name);

    record_failure(worker);

    // 반복 장애 발생 시 자동 복구 제한
    if (worker->failure_count >= MAX_FAILURES) {
        worker->state = LOCKED;
        worker->recovery_time = 0;

        watchdog_log("[Watchdog] %s state: LOCKED\n",
               worker->name);

        watchdog_log("[Watchdog] %s automatic recovery disabled\n",
               worker->name);

        return;
    }

    // 자동 복구 예약
    worker->recovery_time =
        get_current_time() + RECOVERY_DELAY;

    worker->state = RECOVERING;

    watchdog_log("[Watchdog] %s restarting in %d seconds...\n",
           worker->name, RECOVERY_DELAY);
}

// 프로세스 실행 및 복구 실패 처리
void handle_startup_failure(Worker *worker)
{
    close_ready_pipe(worker);

    worker->pid = -1;
    worker->restart_pending = 0;

    // 수동 복구 실패 시 LOCKED 상태 유지
    if (worker->manual_recovery) {
        record_failure(worker);

        worker->manual_recovery = 0;
        worker->state = LOCKED;
        worker->recovery_time = 0;

        watchdog_log("[Watchdog] %s manual recovery failed\n",
               worker->name);

        watchdog_log("[Watchdog] %s state: LOCKED\n",
               worker->name);

        return;
    }

    // 최초 실행 또는 자동 복구 실패
    schedule_recovery(worker);
}

// 선택한 프로세스의 수동 복구 요청
void request_manual_recovery(Worker *worker)
{
    // LOCKED 상태에서만 수동 복구 허용
    if (worker->state != LOCKED) {
        watchdog_log("[Watchdog] %s is not LOCKED\n",
               worker->name);
        return;
    }

    worker->manual_recovery = 1;
    worker->state = RECOVERING;
    worker->recovery_time = get_current_time();

    watchdog_log("[Watchdog] %s manual recovery requested\n",
           worker->name);
}

// 프로세스 종료 및 장애 확인
void check_worker(Worker *worker)
{
    pid_t result;
    int status;

    if (worker->pid <= 0)
        return;

    result = waitpid(worker->pid, &status, WNOHANG);

    if (result == worker->pid) {
        watchdog_log("[Watchdog] %s stopped (PID: %d)\n",
               worker->name, worker->pid);

        if (WIFSIGNALED(status)) {
            watchdog_log("[Watchdog] Terminated by signal: %d\n",
                   WTERMSIG(status));
        } else if (WIFEXITED(status)) {
            watchdog_log("[Watchdog] Exit code: %d\n",
                   WEXITSTATUS(status));
        }

        if (!running) {
            close_ready_pipe(worker);
            worker->pid = -1;
            worker->state = FAILED;
            return;
        }

        if (worker->state == RECOVERING)
            handle_startup_failure(worker);
        else
            schedule_recovery(worker);

    } else if (result < 0) {
        if (errno == EINTR)
            return;

        perror("waitpid failed");

        if (errno == ECHILD) {
            if (worker->state == RECOVERING)
                handle_startup_failure(worker);
            else
                schedule_recovery(worker);
        }
    }
}

// 자동 및 수동 복구 실행
void recover_worker(Worker *worker)
{
    if (!running || worker->state != RECOVERING)
        return;

    // 이미 실행 성공 신호를 기다리는 경우
    if (worker->pid > 0)
        return;

    if (get_current_time() < worker->recovery_time)
        return;

    worker->recovery_count++;
    worker->restart_pending = 1;

    if (worker->manual_recovery) {
        watchdog_log("[Watchdog] Manually recovering %s...\n",
               worker->name);
    } else {
        watchdog_log("[Watchdog] Automatically recovering %s...\n",
               worker->name);
    }

    worker->pid = start_worker(worker);

    if (worker->pid < 0) {
        handle_startup_failure(worker);
        return;
    }

    watchdog_log("[Watchdog] %s restart attempts: %d\n",
           worker->name, worker->recovery_count);

    watchdog_log("[Watchdog] %s waiting for ready signal...\n",
           worker->name);
}

// 실행 성공 신호 확인 및 복구 결과 처리
void check_worker_ready(Worker *worker)
{
    int result;

    if (!running ||
        worker->state != RECOVERING ||
        worker->pid <= 0)
        return;

    result = check_ready_signal(worker);

    // 실행 성공 신호 수신
    if (result == 1) {
        close_ready_pipe(worker);

        worker->state = RUNNING;
        worker->recovery_time = 0;

        watchdog_log("[Watchdog] %s ready signal received\n",
               worker->name);

        watchdog_log("[Watchdog] %s state: RUNNING\n",
               worker->name);

        // 복구 실행 성공 횟수 증가
        if (worker->restart_pending) {
            worker->recovery_success_count++;

            watchdog_log("[Watchdog] %s successful recoveries: %d\n",
                   worker->name,
                   worker->recovery_success_count);
        }

        // 수동 복구 성공 시 최근 장애 이력 초기화
        if (worker->manual_recovery) {
            memset(worker->failure_times, 0,
                   sizeof(worker->failure_times));

            worker->failure_count = 0;

            watchdog_log("[Watchdog] %s manual recovery successful\n",
                   worker->name);

            watchdog_log("[Watchdog] %s recent failures cleared\n",
                   worker->name);
        }

        worker->manual_recovery = 0;
        worker->restart_pending = 0;

        return;
    }

    // 아직 신호를 기다리는 중
    if (result == 0 &&
        get_current_time() < worker->startup_deadline)
        return;

    // 실행 성공 신호 수신 실패
    watchdog_log("[Watchdog] %s startup failed or timed out\n",
           worker->name);

    // 실패한 프로세스 종료 요청
    if (kill(worker->pid, SIGKILL) < 0 &&
        errno != ESRCH) {
        perror("Failed to terminate worker");
    }

    // 파이프 정리
    close_ready_pipe(worker);

    // 다음 감시 주기에서 check_worker()가
    // 프로세스 종료 확인 및 실패 처리를 수행
}

// 프로세스 상태를 문자열로 변환
const char *get_state_string(WorkerState state)
{
    switch (state) {
        case RUNNING:
            return "RUNNING";

        case FAILED:
            return "FAILED";

        case RECOVERING:
            return "RECOVERING";

        case LOCKED:
            return "LOCKED";

        default:
            return "UNKNOWN";
    }
}

// 전체 프로세스 상태 출력
void print_worker_status(void)
{
    int i;
    time_t now = get_current_time();

    printf("\n========== Worker Status ==========\n");

    for (i = 0; i < WORKER_COUNT; i++) {
        prune_failure_history(&workers[i], now);

        printf("%s | PID: %d | State: %s\n",
               workers[i].name,
               workers[i].pid,
               get_state_string(workers[i].state));

        printf("  Recent failures: %d/%d\n",
               workers[i].failure_count,         // 최근 60초 이내 장애 횟수 출력
               MAX_FAILURES);

        printf("  Total failures: %d\n",
               workers[i].total_failure_count);   // 전체 누적 장애 횟수 출력

        printf("  Restart attempts: %d\n",
               workers[i].recovery_count);        // 전체 복구 시도 횟수 출력

        printf("  Successful recoveries: %d\n",
               workers[i].recovery_success_count);  // 전체 복구 성공 횟수 출력
    }

    printf("===================================\n\n");
}

// 다음 프로세스 선택
void select_next_worker(void)
{
    selected_worker =
        (selected_worker + 1) % WORKER_COUNT;

    watchdog_log("[Watchdog] Selected worker: %s\n",
           workers[selected_worker].name);
}

// 이전 프로세스 선택
void select_previous_worker(void)
{
    selected_worker =
        (selected_worker + WORKER_COUNT - 1) % WORKER_COUNT;

    watchdog_log("[Watchdog] Selected worker: %s\n",
           workers[selected_worker].name);
}

// 현재 선택된 프로세스의 수동 복구 요청
void recover_selected_worker(void)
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

// 터미널 입력 처리
void handle_user_input(void)
{
    static int input_enabled = 1;

    struct pollfd pfd;
    char buffer[128];
    ssize_t count;
    int result;
    int i;

    if (!input_enabled)
        return;

    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    pfd.revents = 0;

    // 입력 여부만 확인하고 대기하지 않음
    result = poll(&pfd, 1, 0);

    if (result <= 0)
        return;

    if (pfd.revents & POLLIN) {
        count = read(STDIN_FILENO,
                     buffer, sizeof(buffer));

        if (count == 0) {
            input_enabled = 0;
            return;
        }

        if (count < 0)
            return;

        for (i = 0; i < count && running; i++) {
            switch (buffer[i]) {
                case '1':
                    request_manual_recovery(&workers[0]);
                    break;

                case '2':
                    request_manual_recovery(&workers[1]);
                    break;

                case '3':
                    request_manual_recovery(&workers[2]);
                    break;

                case 'a':
                    select_previous_worker();
                    break;

                case 'd':
                    select_next_worker();
                    break;

                case 'r':
                    recover_selected_worker();
                    break;

                case 'm':
                    toggle_display_mode();
                    break;

                case 's':
                    print_worker_status();
                    break;

                case 'q':
                    running = 0;
                    break;

                case '\n':
                case '\r':
                case ' ':
                    break;

                default:
                    watchdog_log("[Watchdog] Unknown command\n");
                    break;
            }
        }
    } else if (pfd.revents &
               (POLLHUP | POLLERR | POLLNVAL)) {
        input_enabled = 0;
    }
}

// 전체 프로세스 종료 및 자원 정리
void stop_all_workers(void)
{
    int i;

    // 전체 프로세스 종료 요청
    for (i = 0; i < WORKER_COUNT; i++) {
        if (workers[i].pid > 0)
            kill(workers[i].pid, SIGTERM);
    }

    // 프로세스 종료 확인 및 파이프 정리
    for (i = 0; i < WORKER_COUNT; i++) {
        if (workers[i].pid > 0) {
            while (waitpid(workers[i].pid, NULL, 0) < 0) {
                if (errno != EINTR)
                    break;
            }

            workers[i].pid = -1;
        }

        close_ready_pipe(&workers[i]);

        watchdog_log("[Watchdog] %s total failures: %d\n",
               workers[i].name,
               workers[i].total_failure_count);

        watchdog_log("[Watchdog] %s total restart attempts: %d\n",
               workers[i].name,
               workers[i].recovery_count);

        watchdog_log("[Watchdog] %s successful recoveries: %d\n",
               workers[i].name,
               workers[i].recovery_success_count);
    }
}

int main(void)
{
    int i;

    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    watchdog_log("[Watchdog] Started (PID: %d)\n", getpid());

    printf("\n========== Commands ==========\n");
    printf("1 : Recover worker1\n");
    printf("2 : Recover worker2\n");
    printf("3 : Recover worker3\n");
    printf("a : Select previous worker\n");
    printf("d : Select next worker\n");
    printf("r : Recover selected worker\n");
    printf("m : Toggle display mode\n");
    printf("s : Show worker status\n");
    printf("q : Quit watchdog\n");
    printf("==============================\n\n");

    // 전체 프로세스 최초 실행
    for (i = 0; i < WORKER_COUNT && running; i++) {
        workers[i].pid = start_worker(&workers[i]);

        if (workers[i].pid < 0) {
            schedule_recovery(&workers[i]);
        } else {
            workers[i].state = RECOVERING;

            watchdog_log("[Watchdog] %s waiting for ready signal...\n",
                   workers[i].name);
        }
    }

    // 프로세스 감시 및 복구
    while (running) {
        // 프로세스 종료 및 장애 확인
        for (i = 0; i < WORKER_COUNT && running; i++)
            check_worker(&workers[i]);

        // 실행 성공 신호 확인
        for (i = 0; i < WORKER_COUNT && running; i++)
            check_worker_ready(&workers[i]);

        // 사용자 입력 확인
        if (running)
            handle_user_input();

        // 자동 및 수동 복구 실행
        for (i = 0; i < WORKER_COUNT && running; i++)
            recover_worker(&workers[i]);

        if (running)
            sleep(CHECK_INTERVAL);
    }

    stop_all_workers();

    watchdog_log("[Watchdog] Stopped\n");

    return EXIT_SUCCESS;
}