#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <errno.h>

#define WORKER_PATH "./worker3"
#define CHECK_INTERVAL 1
#define RECOVERY_DELAY 3

// watchdog 실행 상태
static volatile sig_atomic_t running = 1;

// 종료 시그널 처리
void signal_handler(int sig)
{
    (void)sig;
    running = 0;
}

// worker 프로세스 실행
pid_t start_worker(void)
{
    pid_t pid = fork();

    if (pid < 0)
    {
        perror("fork failed");
        return -1;
    }

    // 자식 프로세스
    if (pid == 0)
    {
        execl(WORKER_PATH, "worker3", (char *)NULL);

        // exec 실패 시 실행
        perror("exec failed");
        _exit(EXIT_FAILURE);
    }

    // 부모 프로세스
    printf("[Watchdog] Worker3 launched (PID: %d)\n", pid);

    return pid;
}

int main(void)
{
    pid_t worker_pid;
    pid_t result;
    int status;
    int recovery_count = 0;

    // 종료 시그널 등록
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    printf("[Watchdog] Started (PID: %d)\n", getpid());

    // 최초 worker 실행
    worker_pid = start_worker();

    if (worker_pid < 0)
    {
        return EXIT_FAILURE;
    }

    // 프로세스 감시
    while (running)
    {
        result = waitpid(worker_pid, &status, WNOHANG);

        // worker 종료 감지
        if (result == worker_pid)
        {
            printf("[Watchdog] Worker3 stopped (PID: %d)\n",
                   worker_pid);

            worker_pid = -1;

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

            if (!running)
            {
                break;
            }

            printf("[Watchdog] Restarting in %d seconds...\n",
                   RECOVERY_DELAY);

            sleep(RECOVERY_DELAY);

            if (!running)
            {
                break;
            }

            // worker 재실행
            worker_pid = start_worker();

            if (worker_pid < 0)
            {
                break;
            }

            recovery_count++;

            printf("[Watchdog] Restart attempts: %d\n",
                   recovery_count);
        }
        else if (result < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }

            perror("waitpid failed");

            if (errno == ECHILD)
            {
                worker_pid = -1;
            }

            break;
        }

        // 감시 주기
        if (running)
        {
            sleep(CHECK_INTERVAL);
        }
    }

    // watchdog 종료 시 자식 프로세스 정리
    if (worker_pid > 0)
    {
        kill(worker_pid, SIGTERM);

        while (waitpid(worker_pid, NULL, 0) < 0)
        {
            if (errno != EINTR)
            {
                break;
            }
        }
    }

    printf("[Watchdog] Total restart attempts: %d\n",
           recovery_count);

    printf("[Watchdog] Stopped\n");

    return EXIT_SUCCESS;
}