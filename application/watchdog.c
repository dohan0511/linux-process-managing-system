#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <errno.h>
#include <time.h>

#define WORKER_COUNT 3
#define CHECK_INTERVAL 1
#define RECOVERY_DELAY 3

// 프로세스 상태 정의
typedef enum
{
    RUNNING,
    FAILED,
    RECOVERING
} WorkerState;

// 프로세스별 관리 정보
typedef struct
{
    const char *name;
    const char *path;

    pid_t pid;
    WorkerState state;

    int recovery_count;
    time_t recovery_time;

} Worker;

// 감시 대상 프로세스 배열
static Worker workers[WORKER_COUNT] =
{
    {"worker1", "./worker1", -1, FAILED, 0, 0},
    {"worker2", "./worker2", -1, FAILED, 0, 0},
    {"worker3", "./worker3", -1, FAILED, 0, 0}
};

// watchdog 실행 상태
static volatile sig_atomic_t running = 1;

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

// worker 프로세스 실행
pid_t start_worker(Worker *worker)
{
    pid_t pid = fork();

    if (pid < 0)
    {
        perror("fork failed");
        return -1;
    }

    if (pid == 0)
    {
        execl(worker->path, worker->name, (char *)NULL);

        perror("exec failed");
        _exit(EXIT_FAILURE);
    }

    printf("[Watchdog] %s launched (PID: %d)\n",
           worker->name, pid);

    return pid;
}

// worker 복구 예약
void schedule_recovery(Worker *worker)
{
    worker->pid = -1;
    worker->state = FAILED;

    printf("[Watchdog] %s state: FAILED\n",
           worker->name);

    worker->recovery_time =
        get_current_time() + RECOVERY_DELAY;

    worker->state = RECOVERING;

    printf("[Watchdog] %s restarting in %d seconds...\n",
           worker->name, RECOVERY_DELAY);
}

// worker 종료 여부 확인
void check_worker(Worker *worker)
{
    pid_t result;
    int status;

    if (worker->state != RUNNING || worker->pid <= 0)
        return;

    // 프로세스 종료 여부를 비차단 방식으로 확인
    result = waitpid(worker->pid, &status, WNOHANG);

    if (result == worker->pid)
    {
        printf("[Watchdog] %s stopped (PID: %d)\n",
               worker->name, worker->pid);

        // 종료 원인 확인
        if (WIFSIGNALED(status))
        {
            printf("[Watchdog] Terminated by signal: %d\n",
                   WTERMSIG(status));
        }
        else if (WIFEXITED(status))
        {
            printf("[Watchdog] Exit code: %d\n",
                   WEXITSTATUS(status));
        }

        if (running)
        {
            schedule_recovery(worker);
        }
        else
        {
            worker->pid = -1;
            worker->state = FAILED;
        }
    }
    else if (result < 0)
    {
        if (errno == EINTR)
            return;

        perror("waitpid failed");

        if (errno == ECHILD)
        {
            schedule_recovery(worker);
        }
    }
}

// 복구 예정 시간이 지난 worker 재실행
void recover_worker(Worker *worker)
{
    if (!running || worker->state != RECOVERING)
        return;

    // 복구 예정 시간 확인
    if (get_current_time() < worker->recovery_time)
        return;

    worker->recovery_count++;

    printf("[Watchdog] Recovering %s...\n",
           worker->name);

    worker->pid = start_worker(worker);

    if (worker->pid < 0)
    {
        schedule_recovery(worker);
        return;
    }

    worker->state = RUNNING;

    printf("[Watchdog] %s restart attempts: %d\n",
           worker->name, worker->recovery_count);
}

// 모든 worker 종료
void stop_all_workers(void)
{
    int i;

    // 실행 중인 모든 worker에 종료 시그널 전달
    for (i = 0; i < WORKER_COUNT; i++)
    {
        if (workers[i].pid > 0)
        {
            kill(workers[i].pid, SIGTERM);
        }
    }

    // 모든 자식 프로세스 종료 확인
    for (i = 0; i < WORKER_COUNT; i++)
    {
        if (workers[i].pid > 0)
        {
            while (waitpid(workers[i].pid, NULL, 0) < 0)
            {
                if (errno != EINTR)
                    break;
            }

            workers[i].pid = -1;
        }

        printf("[Watchdog] %s total restart attempts: %d\n",
               workers[i].name,
               workers[i].recovery_count);
    }
}

int main(void)
{
    int i;

    // 종료 시그널 등록
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    printf("[Watchdog] Started (PID: %d)\n", getpid());

    // 모든 worker 실행
    for (i = 0; i < WORKER_COUNT && running; i++)
    {
        workers[i].pid = start_worker(&workers[i]);

        if (workers[i].pid < 0)
        {
            schedule_recovery(&workers[i]);
        }
        else
        {
            workers[i].state = RUNNING;
        }
    }

    // 다중 프로세스 감시 및 복구
    while (running)
    {
        // 모든 worker의 종료 여부 확인
        for (i = 0; i < WORKER_COUNT && running; i++)
        {
            check_worker(&workers[i]);
        }

        // 복구 대상 worker 확인 및 재실행
        for (i = 0; i < WORKER_COUNT && running; i++)
        {
            recover_worker(&workers[i]);
        }

        if (running)
            sleep(CHECK_INTERVAL);
    }

    // watchdog 종료 시 모든 worker 정리
    stop_all_workers();

    printf("[Watchdog] Stopped\n");

    return EXIT_SUCCESS;
}