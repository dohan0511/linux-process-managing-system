#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include "hardware.h"

// worker별 로그 파일 경로
static const char *worker_log_paths[WORKER_COUNT] = {
    "../logs/worker1.log",
    "../logs/worker2.log",
    "../logs/worker3.log"
};

// 로그 읽기 버퍼 크기
#define LOG_LINE_SIZE 256
#define LOG_READ_SIZE 1024

// 하드웨어 입력 장치 파일 디스크립터
static int rotary_fd = -1;
static int button_fd = -1;

// 하드웨어 출력 장치 파일 디스크립터
static int lcd_fd = -1;
static int led_fd = -1;
static int buzzer_fd = -1;

// 이전 LCD 및 LED 출력값
static char previous_lcd[LCD_BUFFER_SIZE] = {0};
static char previous_led = '\0';

// 현재 선택된 worker 프로세스의 인덱스
static int selected_worker = 0;

// worker별 이전 누적 장애 횟수
static int previous_failure_counts[WORKER_COUNT] = {0};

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

// 선택된 프로세스의 LCD 상태 출력 문자열 생성
void build_status_display(const Worker *workers,
                          char *line1, char *line2)
{
    const Worker *worker = &workers[selected_worker];
    char buffer[64];

    // 첫 번째 줄: 프로세스 번호 및 상태
    snprintf(line1, LCD_LINE_SIZE, "W%d %s",
             selected_worker + 1,
             get_state_string(worker->state));

    // 두 번째 줄: PID 및 누적 복구 성공 횟수
    if (worker->pid > 0)
    {
        snprintf(buffer, sizeof(buffer), "PID:%d R:%d",
                 (int)worker->pid,
                 worker->recovery_success_count);
    }
    else
    {
        snprintf(buffer, sizeof(buffer), "PID:- R:%d",
                 worker->recovery_success_count);
    }

    snprintf(line2, LCD_LINE_SIZE, "%.16s", buffer);
}

// 로그 파일의 마지막 완성된 행 읽기
static int read_latest_log(const char *path, char *line)
{
    FILE *fp;
    char buffer[LOG_READ_SIZE + 1];
    char *end;
    char *start;
    long file_size;
    long offset;
    size_t bytes_read;
    size_t length;

    // 로그 파일 열기
    fp = fopen(path, "r");

    if (fp == NULL)
    {
        return 0;
    }

    // 로그 파일 크기 확인
    if (fseek(fp, 0, SEEK_END) != 0)
    {
        fclose(fp);
        return 0;
    }

    file_size = ftell(fp);

    if (file_size <= 0)
    {
        fclose(fp);
        return 0;
    }

    // 파일의 마지막 부분만 읽기
    offset = file_size > LOG_READ_SIZE ?
             file_size - LOG_READ_SIZE : 0;

    if (fseek(fp, offset, SEEK_SET) != 0)
    {
        fclose(fp);
        return 0;
    }

    bytes_read = fread(buffer, 1,
                       (size_t)(file_size - offset), fp);

    if (ferror(fp))
    {
        fclose(fp);
        return 0;
    }

    fclose(fp);

    buffer[bytes_read] = '\0';

    // 마지막으로 기록이 완료된 행 찾기
    end = strrchr(buffer, '\n');

    if (end == NULL)
    {
        return 0;
    }

    *end = '\0';

    start = strrchr(buffer, '\n');

    if (start != NULL)
    {
        start++;
    }
    else
    {
        // 파일 중간부터 읽은 불완전한 행 제외
        if (offset > 0)
        {
            return 0;
        }

        start = buffer;
    }

    length = strlen(start);

    if (length == 0 || length >= LOG_LINE_SIZE)
    {
        return 0;
    }

    // 최신 로그 문자열 저장
    memcpy(line, start, length + 1);

    return 1;
}

// 선택된 프로세스의 LCD 로그 출력 문자열 생성
static void build_log_display(const Worker *workers,
                              char *line1, char *line2)
{
    const Worker *worker = &workers[selected_worker];
    char log_line[LOG_LINE_SIZE];
    char buffer[64];
    char *data;
    char *pid_start;
    int log_pid;
    double value;

    // 첫 번째 줄: 선택된 프로세스 번호
    snprintf(line1, LCD_LINE_SIZE, "W%c LATEST LOG",
         '1' + selected_worker);

    // 프로세스가 정상 실행 중인지 확인
    if (worker->state != RUNNING || worker->pid <= 0)
    {
        snprintf(line2, LCD_LINE_SIZE, "NOT RUNNING");
        return;
    }

    // 최신 로그 읽기
    if (!read_latest_log(worker_log_paths[selected_worker],
                         log_line))
    {
        snprintf(line2, LCD_LINE_SIZE, "NO LOG DATA");
        return;
    }

    // 로그에 기록된 PID 확인
    pid_start = strstr(log_line, "PID: ");

    if (pid_start == NULL ||
        sscanf(pid_start, "PID: %d", &log_pid) != 1)
    {
        snprintf(line2, LCD_LINE_SIZE, "INVALID LOG");
        return;
    }

    // 이전 프로세스의 로그인지 확인
    if (log_pid != (int)worker->pid)
    {
        snprintf(line2, LCD_LINE_SIZE, "WAITING LOG");
        return;
    }

    // 프로세스별 측정값 추출
    switch (selected_worker)
    {
        case 0:
            // worker1: CPU 온도
            data = strstr(log_line, "CPU Temperature: ");

            if (data != NULL &&
                sscanf(data, "CPU Temperature: %lf",
                       &value) == 1)
            {
                snprintf(buffer, sizeof(buffer),
                         "CPU TEMP: %.1fC", value);
            }
            else if (data != NULL &&
                     strstr(data, "N/A") != NULL)
            {
                snprintf(buffer, sizeof(buffer),
                         "CPU TEMP: N/A");
            }
            else
            {
                snprintf(buffer, sizeof(buffer),
                         "INVALID LOG");
            }

            break;

        case 1:
            // worker2: 메모리 사용률
            data = strrchr(log_line, '(');

            if (data != NULL &&
                sscanf(data, "(%lf%%)", &value) == 1)
            {
                snprintf(buffer, sizeof(buffer),
                         "MEMORY: %.2f%%", value);
            }
            else
            {
                snprintf(buffer, sizeof(buffer),
                         "INVALID LOG");
            }

            break;

        case 2:
            // worker3: 시스템 가동 시간
            data = strstr(log_line, "Uptime: ");

            if (data != NULL &&
                sscanf(data, "Uptime: %lf", &value) == 1)
            {
                snprintf(buffer, sizeof(buffer),
                         "UPTIME: %.0fs", value);
            }
            else
            {
                snprintf(buffer, sizeof(buffer),
                         "INVALID LOG");
            }

            break;

        default:
            snprintf(buffer, sizeof(buffer),
                     "INVALID WORKER");
            break;
    }

    // LCD 규격에 맞게 최대 16글자 저장
    snprintf(line2, LCD_LINE_SIZE, "%.16s", buffer);
}

// 현재 LCD 모드에 따른 출력 문자열 생성
static void build_lcd_display(const Worker *workers,
                              char *line1, char *line2)
{
    if (display_mode == STATUS_MODE)
    {
        build_status_display(workers, line1, line2);
    }
    else
    {
        build_log_display(workers, line1, line2);
    }
}

// 터미널에서 LCD 출력 형태 확인
void print_virtual_lcd(const Worker *workers)
{
    char line1[LCD_LINE_SIZE];
    char line2[LCD_LINE_SIZE];

    // 현재 LCD 화면 모드에 따라 문자열 생성
    build_lcd_display(workers, line1, line2);

    printf("\n===== Virtual LCD =====\n");
    printf("+----------------+\n");
    printf("|%-16s|\n", line1);
    printf("|%-16s|\n", line2);
    printf("+----------------+\n\n");

    // 가상 LED 상태 출력
    char led_state = get_led_state(workers);

    printf("[Virtual LED] GREEN: %s | RED: %s\n",
        led_state == LED_GREEN ? "ON" : "OFF",
        led_state == LED_RED ? "ON" : "OFF");
}

// 전체 프로세스 상태에 따른 LED 제어값 판단
char get_led_state(const Worker *workers)
{
    for (int i = 0; i < WORKER_COUNT; i++)
    {
        // 하나라도 정상 실행 상태가 아니면 빨간색
        if (workers[i].state != RUNNING)
        {
            return LED_RED;
        }
    }

    // 모든 프로세스가 정상 실행 중이면 녹색
    return LED_GREEN;
}

// 새로운 장애 발생 여부 확인 -> 부저를 작동 판단
int check_new_failure(const Worker *workers)
{
    int new_failure = 0;

    for (int i = 0; i < WORKER_COUNT; i++)
    {
        // 이전보다 누적 장애 횟수가 증가했는지 확인
        if (workers[i].total_failure_count >
            previous_failure_counts[i])
        {
            new_failure = 1;
        }

        // 현재 누적 장애 횟수 저장
        previous_failure_counts[i] =
            workers[i].total_failure_count;
    }

    return new_failure;
}

// 로터리 엔코더 입력 처리
static void handle_rotary_input(Worker *workers)
{
    char buffer[8];
    ssize_t count;

    // 장치가 열려 있지 않으면 처리하지 않음
    if (rotary_fd < 0)
        return;

    count = read(rotary_fd, buffer, sizeof(buffer) - 1);

    // 입력 데이터가 없는 경우
    if (count < 0)
    {
        if (errno == EAGAIN ||
            errno == EWOULDBLOCK ||
            errno == EINTR)
        {
            return;
        }

        watchdog_log("[Hardware] Rotary read failed\n");

        close(rotary_fd);
        rotary_fd = -1;
        return;
    }

    // 장치 연결 종료 처리
    if (count == 0)
    {
        close(rotary_fd);
        rotary_fd = -1;
        return;
    }

    // 문자열 종료 문자 추가
    buffer[count] = '\0';

    // 로터리 입력에 따른 기능 실행
    if (strcmp(buffer, "CW\n") == 0)
    {
        select_next_worker(workers);
    }
    else if (strcmp(buffer, "CCW\n") == 0)
    {
        select_previous_worker(workers);
    }
    else if (strcmp(buffer, "SW\n") == 0)
    {
        toggle_display_mode();
    }
    else
    {
        watchdog_log("[Hardware] Unknown rotary input\n");
    }
}

// RESET 버튼 입력 처리
static void handle_button_input(Worker *workers)
{
    char button_value;
    ssize_t count;

    // 장치가 열려 있지 않으면 처리하지 않음
    if (button_fd < 0)
        return;

    count = read(button_fd, &button_value, 1);

    // 입력 데이터가 없는 경우
    if (count < 0)
    {
        if (errno == EAGAIN ||
            errno == EWOULDBLOCK ||
            errno == EINTR)
        {
            return;
        }

        watchdog_log("[Hardware] Button read failed\n");

        close(button_fd);
        button_fd = -1;
        return;
    }

    // 장치 연결 종료 처리
    if (count == 0)
    {
        close(button_fd);
        button_fd = -1;
        return;
    }

    // RESET 버튼 입력 시 선택된 worker 복구 요청
    if (button_value == '1')
    {
        recover_selected_worker(workers);
    }
    else
    {
        watchdog_log("[Hardware] Unknown button input\n");
    }
}

// 전체 하드웨어 입력 처리
void handle_hardware_input(Worker *workers)
{
    handle_rotary_input(workers);
    handle_button_input(workers);
}

// 실제 LCD 장치 출력 처리
static void update_lcd_output(const Worker *workers)
{
    char line1[LCD_LINE_SIZE];
    char line2[LCD_LINE_SIZE];
    char buffer[LCD_BUFFER_SIZE];
    ssize_t count;
    size_t length;

    // LCD 장치가 열려 있지 않으면 출력하지 않음
    if (lcd_fd < 0)
        return;

    // 현재 LCD 화면 문자열 생성
    build_lcd_display(workers, line1, line2);

    // LCD 장치에 전달할 문자열 생성
    snprintf(buffer, sizeof(buffer),
             "%-16s\n%-16s", line1, line2);

    // 이전 출력과 동일하면 갱신하지 않음
    if (strcmp(buffer, previous_lcd) == 0)
        return;

    length = strlen(buffer);

    // LCD 장치에 문자열 전달
    count = write(lcd_fd, buffer, length);

    // 정상적으로 출력된 경우 이전 출력값 갱신
    if (count == (ssize_t)length)
    {
        memcpy(previous_lcd, buffer, length + 1);
    }
    else if (count < 0 &&
             (errno == EAGAIN ||
              errno == EWOULDBLOCK ||
              errno == EINTR))
    {
        return;
    }
    else
    {
        watchdog_log("[Hardware] LCD write failed\n");

        close(lcd_fd);
        lcd_fd = -1;
        previous_lcd[0] = '\0';
    }
}

// 실제 LED 장치 출력 처리
static void update_led_output(const Worker *workers)
{
    char led_state;
    ssize_t count;

    // LED 장치가 열려 있지 않으면 출력하지 않음
    if (led_fd < 0)
        return;

    // 전체 프로세스 상태에 따른 LED 제어값 확인
    led_state = get_led_state(workers);

    // 이전 LED 상태와 동일하면 출력하지 않음
    if (led_state == previous_led)
        return;

    // LED 장치에 제어값 전달
    count = write(led_fd, &led_state, 1);

    // 정상적으로 출력된 경우 이전 상태 갱신
    if (count == 1)
    {
        previous_led = led_state;
    }
    else if (count < 0 &&
             (errno == EAGAIN ||
              errno == EWOULDBLOCK ||
              errno == EINTR))
    {
        return;
    }
    else
    {
        watchdog_log("[Hardware] LED write failed\n");

        close(led_fd);
        led_fd = -1;
        previous_led = '\0';
    }
}

// 실제 Buzzer 장치 출력 처리
static void update_buzzer_output(int new_failure)
{
    char buzzer_state = BUZZER_ON;
    ssize_t count;

    // 장치가 열려 있지 않거나 새로운 장애가 없으면 생략
    if (buzzer_fd < 0 || !new_failure)
        return;

    // 새로운 장애 발생 시 Buzzer 작동 요청
    count = write(buzzer_fd, &buzzer_state, 1);

    // 정상적으로 전달된 경우
    if (count == 1)
        return;

    // 일시적인 쓰기 오류
    if (count < 0 &&
        (errno == EAGAIN ||
         errno == EWOULDBLOCK ||
         errno == EINTR))
    {
        watchdog_log("[Hardware] Buzzer alert not delivered\n");
        return;
    }

    // 장치 출력 실패 처리
    watchdog_log("[Hardware] Buzzer write failed\n");

    close(buzzer_fd);
    buzzer_fd = -1;
}

// 전체 하드웨어 출력 처리
void update_hardware_output(const Worker *workers,
                            int new_failure)
{
    update_lcd_output(workers);
    update_led_output(workers);
    update_buzzer_output(new_failure);
}

// 하드웨어 장치 파일 열기
static int open_hardware_device(const char *path, int flags)
{
    int fd;

    // 비차단 접근 및 worker의 FD 상속 방지
    fd = open(path, flags | O_NONBLOCK | O_CLOEXEC);

    if (fd < 0)
    {
        watchdog_log("[Hardware] Cannot open %s: %s\n",
                     path, strerror(errno));

        return -1;
    }

    watchdog_log("[Hardware] Opened %s (FD: %d)\n",
                 path, fd);

    return fd;
}

// 전체 하드웨어 장치 초기화
void init_hardware(void)
{
    // 입력 장치 열기
    rotary_fd = open_hardware_device(ROTARY_DEVICE,
                                     O_RDONLY);

    button_fd = open_hardware_device(BUTTON_DEVICE,
                                     O_RDONLY);

    // 출력 장치 열기
    lcd_fd = open_hardware_device(LCD_DEVICE,
                                  O_WRONLY);

    led_fd = open_hardware_device(LED_DEVICE,
                                  O_WRONLY);

    buzzer_fd = open_hardware_device(BUZZER_DEVICE,
                                     O_WRONLY);

    // 이전 출력값 초기화
    previous_lcd[0] = '\0';
    previous_led = '\0';
}

// 하드웨어 장치 파일 닫기
static void close_hardware_device(int *fd)
{
    // 열려 있는 장치만 닫기
    if (*fd < 0)
        return;

    if (close(*fd) < 0)
    {
        watchdog_log("[Hardware] Device close failed: %s\n",
                     strerror(errno));
    }

    // 장치 파일 디스크립터 초기화
    *fd = -1;
}

// 프로그램 종료 시 출력 장치 초기화
static void reset_hardware_output(void)
{
    char lcd_buffer[LCD_BUFFER_SIZE];
    char led_state = LED_OFF;
    char buzzer_state = BUZZER_OFF;

    // Buzzer 정지
    if (buzzer_fd >= 0)
    {
        if (write(buzzer_fd, &buzzer_state, 1) != 1)
        {
            watchdog_log("[Hardware] Buzzer reset failed\n");
        }
    }

    // LED 전체 소등
    if (led_fd >= 0)
    {
        if (write(led_fd, &led_state, 1) != 1)
        {
            watchdog_log("[Hardware] LED reset failed\n");
        }
    }

    // LCD 화면을 공백으로 초기화
    if (lcd_fd >= 0)
    {
        snprintf(lcd_buffer, sizeof(lcd_buffer),
                 "%-16s\n%-16s", "", "");

        size_t length = strlen(lcd_buffer);

        if (write(lcd_fd, lcd_buffer, length) !=
            (ssize_t)length)
        {
            watchdog_log("[Hardware] LCD reset failed\n");
        }
    }
}

// 전체 하드웨어 장치 종료 및 자원 정리
void close_hardware(void)
{
    // 출력 장치 초기화
    reset_hardware_output();

    // 입력 장치 닫기
    close_hardware_device(&rotary_fd);
    close_hardware_device(&button_fd);

    // 출력 장치 닫기
    close_hardware_device(&lcd_fd);
    close_hardware_device(&led_fd);
    close_hardware_device(&buzzer_fd);

    // 이전 출력값 초기화
    previous_lcd[0] = '\0';
    previous_led = '\0';

    watchdog_log("[Hardware] Device cleanup completed\n");
}
