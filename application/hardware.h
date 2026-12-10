#ifndef HARDWARE_H
#define HARDWARE_H

#include "watchdog.h"

// 하드웨어 입력 장치 파일 경로
#define ROTARY_DEVICE "/dev/rotary"
#define BUTTON_DEVICE "/dev/button"

// 하드웨어 출력 장치 파일 경로
#define LCD_DEVICE    "/dev/lcd1602"
#define LED_DEVICE    "/dev/led"
#define BUZZER_DEVICE "/dev/buzzer"

// LCD1602 화면 규격
#define LCD_COLS 16
#define LCD_ROWS 2
#define LCD_LINE_SIZE (LCD_COLS + 1)
#define LCD_BUFFER_SIZE (LCD_COLS * LCD_ROWS + 2)

// LED 제어값
#define LED_OFF   '0'
#define LED_GREEN '1'
#define LED_RED   '2'

// Buzzer 제어값
#define BUZZER_OFF '0'
#define BUZZER_ON  '1'

// LCD 화면 표시 모드
typedef enum {
    STATUS_MODE,
    LOG_MODE
} DisplayMode;

// 다음 프로세스 선택
void select_next_worker(const Worker *workers);

// 이전 프로세스 선택
void select_previous_worker(const Worker *workers);

// 현재 선택된 프로세스의 수동 복구 요청
void recover_selected_worker(Worker *workers);

// LCD 화면 표시 모드 전환
void toggle_display_mode(void);

// LCD 상태 출력 문자열 생성
void build_status_display(const Worker *workers,
                          char *line1, char *line2);

// 가상 LCD 화면 출력
void print_virtual_lcd(const Worker *workers);

// 전체 프로세스 상태에 따른 LED 제어값 판단
char get_led_state(const Worker *workers);

// 새로운 장애 발생 여부 확인
int check_new_failure(const Worker *workers);

// 하드웨어 입력 처리
void handle_hardware_input(Worker *workers);

// 하드웨어 출력 처리
void update_hardware_output(const Worker *workers,
                            int new_failure);

// 하드웨어 장치 초기화
void init_hardware(void);

// 하드웨어 장치 종료 및 자원 정리
void close_hardware(void);

#endif
