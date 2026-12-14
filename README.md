# linux-process-managing-system
## Linux 프로세스 감시 및 자동 복구 시스템

## 1. 프로젝트 소개

라즈베리파이 4B의 리눅스 환경에서 여러 프로세스의 실행 상태를
감시하고, 장애가 발생한 프로세스를 선택적으로 복구하는 시스템이다.

Watchdog 프로그램과 커널 디바이스 드라이버를 연동하여
하드웨어를 통한 상태 확인 및 수동 복구 기능을 제공한다.

### 주요 기능

- 3개의 Worker 프로세스 생성 및 상태 감시
- 장애 발생 시 3초 후 자동 복구
- 최근 60초 이내 3회 장애 발생 시 자동 복구 제한(LOCKED)
- 로터리 인코더를 이용한 Worker 선택
- RESET 버튼을 이용한 선택적 수동 복구
- LCD, LED, 부저를 이용한 상태 표시 및 장애 알림
- 장애 및 복구 이력 기록

## 2. 시스템 구성

### 프로젝트 디렉터리

```text
linux-process-managing-system/
├── application/
│   ├── watchdog.c
│   ├── watchdog.h
│   ├── hardware.c
│   ├── hardware.h
│   ├── worker1.c
│   ├── worker2.c
│   ├── worker3.c
│   └── Makefile
├── drivers/
│   ├── button/
│   ├── rotary/
│   ├── lcd/
│   ├── led/
│   └── buzzer/
├── logs/
├── tests/
└── README.md
```

### 구성 요소

| 구성 요소 | 주요 역할 |
| :--- | :--- |
| Watchdog | 프로세스 생성, 감시 및 복구 |
| Worker1 | CPU 온도 측정 |
| Worker2 | 메모리 사용량 측정 |
| Worker3 | 시스템 가동 시간 측정 |
| Rotary | Worker 선택 및 LCD 모드 전환 |
| Button | 선택적 수동 복구 요청 |
| LCD | Worker 상태 및 복구 정보 표시 |
| LED | 전체 시스템 상태 표시 |
| Buzzer | 장애 발생 알림 |

## 3. 빌드 및 실행 방법

### 소스 코드 다운로드

```bash
git clone https://github.com/dohan0511/linux-process-managing-system.git
cd linux-process-managing-system
```

### 커널 드라이버 빌드

대상 라즈베리파이의 커널 버전과 일치하는 빌드 환경이 필요하다.

```bash
for driver in button rotary lcd led buzzer
do
    make -C drivers/$driver
done
```

### 응용 프로그램 빌드

```bash
make -C application
```

### 커널 모듈 등록

```bash
sudo insmod drivers/led/led.ko
sudo insmod drivers/lcd/lcd.ko
sudo insmod drivers/rotary/rotary.ko
sudo insmod drivers/button/button.ko
sudo insmod drivers/buzzer/buzzer.ko
```

### Watchdog 실행

```bash
mkdir -p logs
cd application
sudo ./watchdog
```

### 장애 발생 테스트

별도의 터미널에서 Worker를 강제 종료하여
자동 복구 기능을 확인한다.

```bash
sudo kill -9 $(pgrep -x worker1)
```

### 사용자 조작 방법

| 입력 | 기능 |
| :---: | :--- |
| 로터리 회전 | 이전/다음 Worker 선택 |
| 로터리 누름 | LCD 표시 모드 전환 |
| RESET 버튼 | 선택된 LOCKED Worker 수동 복구 |
| `1`, `2`, `3` | 해당 Worker 수동 복구 |
| `a`, `d` | 이전/다음 Worker 선택 |
| `r` | 선택된 Worker 수동 복구 |
| `m` | LCD 표시 모드 전환 |
| `v` | 가상 LCD 출력 |
| `s` | 전체 Worker 상태 확인 |
| `q` | Watchdog 정상 종료 |

## 4. GPIO 핀 배치

GPIO 번호는 BCM 번호를 기준으로 한다.

| 부품 | 연결 단자 | BCM GPIO | 물리 핀 |
| :--- | :---: | :---: | :---: |
| Rotary | CLK | 5 | 29 |
| Rotary | DT | 6 | 31 |
| Rotary | SW | 13 | 33 |
| RESET Button | 입력 | 19 | 35 |
| LCD1602 | RS | 27 | 13 |
| LCD1602 | E | 22 | 15 |
| LCD1602 | D4 | 25 | 22 |
| LCD1602 | D5 | 24 | 18 |
| LCD1602 | D6 | 23 | 16 |
| LCD1602 | D7 | 18 | 12 |
| Red LED | 출력 | 20 | 38 |
| Green LED | 출력 | 21 | 40 |
| Buzzer | 제어 | 26 | 37 |

- LCD: 4비트 병렬 통신 방식
- 가변저항: LCD 명암 조절
- LED: 전류 제한 저항 연결
- 모든 장치의 GND 공통 연결

## 5. 팀원별 담당 부분

| 팀원 | 담당 부분 | 주요 작업 |
| :---: | :---: | :--- |
| 박지민 | 응용 프로그램 | Watchdog 및 Worker 구현 |
| 팀원 이름 | 입력부 | Rotary, Button 드라이버 구현 |
| 팀원 이름 | 출력부 | LCD, LED, Buzzer 드라이버 구현 |
| 공통 | 시스템 통합 | 회로 구성, 배포, 테스트 및 오류 수정 |
