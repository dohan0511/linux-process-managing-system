#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>
#include <string.h>
#include <errno.h>
#include <limits.h>

#define MEM_PATH "/proc/meminfo"
#define LOG_PATH "../logs/worker2.log"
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
    FILE *mem_file;
    FILE *log_file;

    long mem_total;
    long mem_available;
    long mem_used;

    double usage;

    char line[256];

    time_t now;
    struct tm *time_info;
    char time_str[32];

    // 실행 성공 신호 전송용 파이프
    int ready_fd = get_ready_fd(argc, argv);

    printf("[Worker2] Started (PID: %d)\n", getpid());

    while (1)
    {
        mem_total = 0;
        mem_available = -1;

        // 메모리 정보 파일 열기
        mem_file = fopen(MEM_PATH, "r");

        if (mem_file == NULL)
        {
            perror("Failed to open /proc/meminfo");
            return EXIT_FAILURE;
        }

        // 전체 메모리 및 사용 가능한 메모리 읽기
        while (fgets(line, sizeof(line), mem_file) != NULL)
        {
            if (strncmp(line, "MemTotal:", 9) == 0)
            {
                sscanf(line, "MemTotal: %ld", &mem_total);
            }
            else if (strncmp(line, "MemAvailable:", 13) == 0)
            {
                sscanf(line, "MemAvailable: %ld", &mem_available);
            }
        }

        fclose(mem_file);

        // 메모리 정보 유효성 확인
        if (mem_total <= 0 || mem_available < 0 ||
            mem_available > mem_total)
        {
            fprintf(stderr, "Failed to read memory information\n");
            return EXIT_FAILURE;
        }

        // 사용 중인 메모리 및 사용률 계산
        mem_used = mem_total - mem_available;
        usage = (double)mem_used / mem_total * 100.0;

        // 현재 시간 확인
        now = time(NULL);
        time_info = localtime(&now);

        strftime(time_str, sizeof(time_str),
                 "%Y-%m-%d %H:%M:%S", time_info);

        // 로그 파일 열기 (기존 내용 유지)
        log_file = fopen(LOG_PATH, "a");

        if (log_file == NULL)
        {
            perror("Failed to open worker2.log");
            return EXIT_FAILURE;
        }

        // 현재 시간, PID, 메모리 사용량 기록
        fprintf(log_file,
                "[%s] PID: %d | Memory: %.2f / %.2f MiB (%.2f%%)\n",
                time_str, getpid(),
                mem_used / 1024.0,
                mem_total / 1024.0,
                usage);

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