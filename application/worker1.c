#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include <limits.h>

#define TEMP_PATH "/sys/class/thermal/thermal_zone0/temp"
#define LOG_PATH "../logs/worker1.log"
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
    FILE *temp_file;
    FILE *log_file;

    double temperature;
    int temp_available;

    time_t now;
    struct tm *time_info;
    char time_str[32];

    // 실행 성공 신호 전송용 파이프
    int ready_fd = get_ready_fd(argc, argv);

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