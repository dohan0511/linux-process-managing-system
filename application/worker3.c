#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include <limits.h>

#define LOG_PATH "../logs/worker3.log"
#define INTERVAL 1

// watchdog으로부터 전달받은 파이프 번호 확인
static int get_ready_fd(int argc, char *argv[])
{
    char *end;
    long fd;

    // 단독 실행 시 파이프 사용 안 함
    if (argc < 2)
        return -1;

    errno = 0;
    fd = strtol(argv[1], &end, 10);

    if (errno != 0 || end == argv[1] ||
        *end != '\0' || fd < 3 || fd > INT_MAX) {
        return -1;
    }

    return (int)fd;
}

// 최초 작업 성공 신호 전송
static void notify_ready(int *ready_fd)
{
    char signal = 'R';
    ssize_t result;

    if (*ready_fd < 0)
        return;

    do {
        result = write(*ready_fd, &signal, 1);
    } while (result < 0 && errno == EINTR);

    if (result != 1)
        perror("Failed to send ready signal");

    close(*ready_fd);

    // 최초 한 번만 신호 전송
    *ready_fd = -1;
}

int main(int argc, char *argv[])
{
    FILE *uptime_file;
    FILE *log_file;

    double uptime;
    time_t now;
    struct tm *time_info;
    char time_str[32];

    // 실행 성공 신호 전송용 파이프
    int ready_fd = get_ready_fd(argc, argv);

    printf("[Worker3] Started (PID: %d)\n", getpid());

    while (1)
    {
        // 시스템 가동 시간 읽기
        uptime_file = fopen("/proc/uptime", "r");

        if (uptime_file == NULL)
        {
            perror("Failed to open /proc/uptime");
            return EXIT_FAILURE;
        }

        if (fscanf(uptime_file, "%lf", &uptime) != 1)
        {
            fprintf(stderr, "Failed to read uptime\n");
            fclose(uptime_file);
            return EXIT_FAILURE;
        }

        fclose(uptime_file);

        // 현재 시간 확인
        now = time(NULL);
        time_info = localtime(&now);

        strftime(time_str, sizeof(time_str),
                 "%Y-%m-%d %H:%M:%S", time_info);

        // 로그 파일 열기 (기존 내용 유지)
        log_file = fopen(LOG_PATH, "a");

        if (log_file == NULL)
        {
            perror("Failed to open worker3.log");
            return EXIT_FAILURE;
        }

        // 현재 시간, PID, 시스템 가동 시간 기록
        fprintf(log_file,
                "[%s] PID: %d | Uptime: %.2f seconds\n",
                time_str, getpid(), uptime);

        // 로그 기록 오류 확인
        if (ferror(log_file)) {
            fprintf(stderr, "Failed to write log\n");
            fclose(log_file);
            return EXIT_FAILURE;
        }

        // 로그 저장 완료 확인
        if (fclose(log_file) == EOF) {
            perror("Failed to close log file");
            return EXIT_FAILURE;
        }

        // 최초 로그 기록 성공 신호 전송
        notify_ready(&ready_fd);

        sleep(INTERVAL);
    }

    return EXIT_SUCCESS;
}