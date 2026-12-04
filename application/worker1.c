#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>

#define TEMP_PATH "/sys/class/thermal/thermal_zone0/temp"
#define LOG_PATH "../logs/worker1.log"
#define INTERVAL 1

int main(void)
{
    FILE *temp_file;
    FILE *log_file;

    double temperature;
    int temp_available;

    time_t now;
    struct tm *time_info;
    char time_str[32];

    printf("[Worker1] Started (PID: %d)\n", getpid());

    while (1)
    {
        // CPU 온도 읽기
        temp_available = 0;

        temp_file = fopen(TEMP_PATH, "r");

        if (temp_file != NULL)
        {
            if (fscanf(temp_file, "%lf", &temperature) == 1)
            {
                // 밀리도를 섭씨 온도로 변환
                temperature /= 1000.0;
                temp_available = 1;
            }

            fclose(temp_file);
        }

        // 현재 시간 확인
        now = time(NULL);
        time_info = localtime(&now);

        strftime(time_str, sizeof(time_str),
                 "%Y-%m-%d %H:%M:%S", time_info);

        // 로그 파일 열기 (기존 내용 유지)
        log_file = fopen(LOG_PATH, "a");

        if (log_file == NULL)
        {
            perror("Failed to open worker1.log");
            return EXIT_FAILURE;
        }

        // 현재 시간, PID, CPU 온도 기록
        if (temp_available)
        {
            fprintf(log_file,
                    "[%s] PID: %d | CPU Temperature: %.2f C\n",
                    time_str, getpid(), temperature);
        }
        else
        {
            fprintf(log_file,
                    "[%s] PID: %d | CPU Temperature: N/A\n",
                    time_str, getpid());
        }

        fclose(log_file);

        // 1초 대기
        sleep(INTERVAL);
    }

    return EXIT_SUCCESS;
}