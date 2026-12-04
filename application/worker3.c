#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>

#define LOG_PATH "../logs/worker3.log"
#define INTERVAL 1

int main(void)
{
    FILE *uptime_file;
    FILE *log_file;

    double uptime;
    time_t now;
    struct tm *time_info;
    char time_str[32];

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

        fclose(log_file);

        // 1초 대기
        sleep(INTERVAL);
    }

    return EXIT_SUCCESS;
}