#ifndef HARDWARE_H
#define HARDWARE_H

#include "watchdog.h"

// LCD1602 화면 규격
#define LCD_COLS 16
#define LCD_ROWS 2
#define LCD_LINE_SIZE (LCD_COLS + 1)
#define LCD_BUFFER_SIZE (LCD_COLS * LCD_ROWS + 2)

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

#endif
