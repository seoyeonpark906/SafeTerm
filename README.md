# SafeTerm

**Bash 명령어를 실행하기 전에 위험을 알려 주고, 필요한 경우 사용자의 승인을 받는 tmux 확장 프로젝트입니다.**

여러 터미널을 오가다 보면 작업 경로를 착각하거나 이전 명령어의 옵션을 그대로 남겨 둘 수 있습니다. SafeTerm은 이런 실수를 줄이기 위해 Enter를 누른 시점의 입력을 검사합니다. 명령어와 위험 사유, 예상 피해를 같은 터미널에서 확인하고 실행 여부를 결정할 수 있습니다.

<!-- 시연 이미지 1 — 분할된 tmux 화면에서 HIGH 중앙 경고창이 열린 모습 -->

[설치 및 실행](#설치-및-실행) · [실행 정책](#위험도별-실행-정책) · [사용 예시](#위험도별-사용-예시) · [자동 테스트](#자동-테스트) · [지원 범위와 한계](#지원-범위와-한계)

## 주요 기능

- **실행 전 검사** — Bash Readline에서 편집을 마친 입력을 받아 C 기반 규칙 분석기(Rule-based Analyzer)로 검사합니다.
- **위험도별 경고** — 명령어 이름, 옵션, 인자, 대상 경로를 바탕으로 네 단계의 위험도를 판정합니다.
- **사용자 승인** — 터미널 크기에 맞춰 중앙 경고창이나 상태줄(Status Line)에서 승인 및 취소를 처리합니다.
- **패널별 설정** — tmux의 각 패널(Pane)에서 검사를 따로 켜거나 끌 수 있습니다. 기본값은 **OFF**입니다.
- **예외 처리** — 같은 패널의 중복 승인 요청을 거절하고, 연결 종료나 승인 대기 중 OFF 전환 시 대기 중인 요청을 취소합니다.

## 설치 및 실행

### 1. 개발 환경 준비

Linux에서 대화형 Bash와 Readline의 Emacs 편집 모드를 사용합니다. 빌드에는 C 컴파일러, Make, Autoconf, Automake, pkg-config, yacc 또는 Bison, libevent 2.x와 ncurses 개발 파일이 필요합니다.

Ubuntu 및 Debian 계열에서는 다음과 같이 설치할 수 있습니다.

```bash
sudo apt update
sudo apt install git bash build-essential autoconf automake pkg-config bison libevent-dev libncurses-dev
```

### 2. 소스 빌드

```bash
git clone -b develop https://github.com/seoyeonpark906/SafeTerm.git
cd SafeTerm
sh autogen.sh
./configure
make -j1
```

이미 소스가 있다면 프로젝트 루트에서 `sh autogen.sh`부터 진행합니다. 빌드 결과는 프로젝트 루트의 `./tmux`입니다. 시스템에 설치된 tmux를 교체할 필요가 없습니다.

### 3. 별도 tmux 서버 시작

기존 tmux 세션 밖에서 다음 명령을 실행합니다. `-L`은 별도 소켓을 지정하고, `-f /dev/null`은 새 서버가 사용자 설정을 읽지 않도록 합니다.

```bash
./tmux -L safeterm -f /dev/null new-session -s demo 'bash --noprofile --norc -i'
```

### 4. 현재 패널에서 SafeTerm 켜기

새로 열린 Bash에서 프로젝트 루트를 기준으로 실행합니다.

```bash
set -o emacs
./tmux set-option -p safe-term on
source ./safeterm.bash
```

> **옵션과 Readline 연동이 모두 필요합니다.** 새 패널이나 새 Bash에서도 검사하려면 해당 셸에서 스크립트를 불러오고 패널의 옵션을 확인하세요. 스크립트는 같은 디렉터리의 `tmux` 실행 파일을 사용합니다.

### ON/OFF 전환

현재 패널에서 기본 접두 키 <kbd>Ctrl</kbd> + <kbd>B</kbd>를 누른 뒤 <kbd>:</kbd>를 눌러 tmux 명령 프롬프트를 엽니다. 아래 명령을 한 번에 하나씩 입력합니다.

| 작업 | tmux 명령 |
|---|---|
| 검사 켜기 | `set-option -p safe-term on` |
| 검사 끄기 | `set-option -p safe-term off` |
| 현재 설정 확인 | `show-options -p -v safe-term` |

OFF에서는 새 검사 요청에 위험도 판정을 적용하지 않습니다. 이미 등록된 Readline 키 바인딩은 해당 Bash 세션에 남습니다.

## 위험도별 실행 정책

| 위험도 | 경고 방식 | 실행 조건 |
|---|---|---|
| **SAFE** | 경고 없음 | 즉시 실행 |
| **LOW** | 노란색 상태줄에 위험 사유를 5초간 표시하도록 설정 | 확인 없이 즉시 실행 |
| **MEDIUM** | 주황색 경고와 실행 확인 | 명시적으로 승인해야 실행 |
| **HIGH** | 빨간색 경고와 강조된 실행 확인 | 명시적으로 승인해야 실행 |

LOW는 경고를 표시할 클라이언트가 없거나 여러 명인 경우, 다른 프롬프트나 같은 패널의 승인 요청이 대기 중인 경우에도 실행을 허용합니다. 이때 경고가 생략될 수 있습니다.

- **승인** — <kbd>Y</kbd> 또는 <kbd>y</kbd>
- **취소** — <kbd>N</kbd>, <kbd>n</kbd>, <kbd>Enter</kbd>, <kbd>Esc</kbd> 또는 <kbd>Ctrl</kbd> + <kbd>C</kbd>
- **자동 취소** — 30초 동안 승인하지 않거나 경고창을 강제로 닫으면 실행을 차단합니다.

분석 오류(`SAFETERM_ERROR`)는 별도의 실패 상태입니다. 잘못된 입력, 유효하지 않은 위험도, 경고에 필요한 사유나 예상 피해 누락은 승인 요청 없이 차단합니다.

## 터미널 크기별 경고 UI

MEDIUM과 HIGH는 터미널 높이를 기준으로 표시 방식을 선택한 뒤, 실제 tmux 창의 너비와 높이, 줄바꿈 후 필요한 공간을 확인합니다.

| 터미널 높이 | 기본 표시 방식 | 표시 내용 |
|---|---|---|
| 16행 이상 | 일반 중앙 팝업 | 명령어 원문, 위험도, 사유, 예상 피해, 승인·취소 버튼 |
| 8~15행 | 축약형 중앙 팝업 | 항목 이름과 내용을 같은 줄에 배치 |
| 1~7행 | 상태줄 승인 | 최소한 위험도와 `Y/N`을 표시하고 여유가 있으면 제한 시간과 위험 사유 추가 |

일반 팝업에 내용이 들어가지 않으면 축약형으로 전환합니다. 축약형도 넘치거나 창 너비가 32~43열이면 **스크롤 팝업**을 사용합니다. <kbd>↑</kbd> / <kbd>↓</kbd>로 한 줄씩, <kbd>Page Up</kbd> / <kbd>Page Down</kbd>으로 한 화면씩 이동합니다. 마지막 줄이 보일 때만 승인할 수 있으며 취소는 언제든 가능합니다.

창 너비가 32열 미만이거나 사용 가능한 창 높이가 6행 미만인 경우, 창 전체가 클라이언트 화면에 들어오지 않는 경우에도 상태줄로 전환합니다. 상태줄에서는 명령어 원문과 예상 피해가 생략됩니다. 최소 표시 폭은 `MEDIUM Y/N` 10열, `HIGH Y/N` 8열입니다. 이마저 표시할 수 없으면 실행을 차단합니다.

<!-- 시연 이미지 2 — 일반 팝업, 축약형 팝업, 스크롤 팝업, 상태줄 승인을 같은 명령으로 비교 -->

## 위험도별 사용 예시

SafeTerm을 켠 패널에서 아래 명령을 한 줄씩 입력합니다. LOW와 HIGH는 GNU Coreutils의 도움말 옵션을 이용하므로 실제 복사나 디스크 쓰기 없이 경고를 확인할 수 있습니다.

| 입력 | 예상 판정 | 판정 이유 |
|---|---|---|
| `echo "Hello SafeTerm"` | SAFE | 단순한 문자열 출력 |
| `cp --help` | LOW | 일반 복사 명령 규칙이 적용됨 |
| `echo hello \| cat` | MEDIUM | 파이프가 포함된 복합 셸 문법 |
| `dd --help` | HIGH | 디스크 작업 명령으로 분류됨 |

`--help`를 별도 예외로 처리하지 않기 때문에 도움말 조회에도 경고가 나타납니다. MEDIUM 예시에서 먼저 <kbd>N</kbd>을 누르고 다시 입력해 <kbd>Y</kbd>를 누르면 승인한 경우에만 `hello`가 출력됩니다.

<!-- 시연 이미지 3 — 동일한 MEDIUM 명령을 취소한 경우와 승인한 경우의 출력 비교 -->

## 시스템 구조 및 명령어 처리 흐름

```mermaid
flowchart TD
    A["Bash Readline에서 최종 입력 확보"] --> B["tmux safeterm-check"]
    B --> C{"현재 패널의 safe-term"}
    C -->|OFF| H["원본 입력을 Bash에 제출"]
    C -->|ON| D["입력 검증 및 safeterm_analyze 호출"]
    D --> E{"분석 결과 검증"}
    E -->|SAFE| H
    E -->|LOW| F["상태줄 경고 시도"]
    F --> H
    E -->|MEDIUM / HIGH| G{"팝업 또는 상태줄 승인"}
    G -->|Y / y| H
    G -->|취소 또는 시간 초과| I["입력 버퍼 초기화"]
    E -->|오류| I
```

| 구성 요소 | 역할 |
|---|---|
| [safeterm.bash](safeterm.bash) | Enter, Ctrl+J, Ctrl+O로 제출할 때 `READLINE_LINE`을 표준 입력으로 전달하고 검사 결과를 기다립니다. |
| [cmd-safeterm-check.c](cmd-safeterm-check.c) | 대상 패널과 입력을 검증하고 분석기 호출, 경고 표시, 승인 대기 및 시간 제한을 관리합니다. |
| [safeterm-analyzer.c](safeterm-analyzer.c) · [safeterm-analyzer.h](safeterm-analyzer.h) | 명령을 실행하지 않고 위험도(`risk`), 위험 사유(`reason`), 예상 피해(`impact`)를 반환합니다. |
| [menu.c](menu.c) · [status.c](status.c) · [prompt.c](prompt.c) | tmux 내부에서 중앙 다이얼로그와 상태줄 메시지 및 입력을 처리합니다. |

검사에 성공하면 Bash가 원본 입력을 그대로 제출합니다. 취소되거나 검사 클라이언트가 실패하면 Readline 버퍼를 비워 해당 명령의 실행을 막습니다.

## 자동 테스트

빌드 후 프로젝트 루트의 일반 터미널에서 실행합니다.

```bash
sh regress/safeterm-analyzer.sh
TERM=xterm-256color sh regress/safeterm-popup.sh
```

| 테스트 | 검증 범위 |
|---|---|
| [분석기 단독 테스트](regress/safeterm-analyzer.sh) | 42개 사례로 위험도, 경고 필드, 따옴표, 복합 문법, 잘못된 입력, 길이 및 인수 개수 경계를 검사합니다. |
| [팝업 및 실행 제어 통합 테스트](regress/safeterm-popup.sh) | 별도 tmux 서버에서 경고 내용, 승인·취소, 작은 화면과 스크롤, 중복 요청, 연결 종료, 대기 중 OFF 전환과 Bash 실행 여부를 확인합니다. |

위험 명령어 예시는 분석기 또는 검사 명령에 문자열로만 전달합니다. 실제 Bash 실행 검증에는 출력용 명령을 사용합니다. 30초 자동 취소는 MEDIUM 예시를 입력한 뒤 응답하지 않고 기다려 별도로 확인할 수 있습니다.

## 지원 범위와 한계

| 구분 | 현재 분석 범위 |
|---|---|
| 파일 작업 | `rm`, `cp`, `mv`, `chmod`, `chown`, `chgrp` |
| 디스크·파일 시스템 | `dd`, `mkfs`, `mkfs.*`, `fdisk`, `wipefs` |
| 시스템 전원 | `shutdown`, `reboot`, `poweroff`, `halt` |
| 일반 명령 | `ls`, `pwd`, `echo`, `cat`, `whoami`, `date`, `cd`, `clear`, `true`, `false` |
| 옵션·인자 | 재귀 및 강제 옵션과 결합형, `--`, 일부 광범위 권한 값, 기본적인 `sudo` 사용 |
| 대상 경로 | 루트 및 지정된 시스템 경로, 상위 디렉터리 이동을 나타내는 일부 문자열 |

- **분석 정확도** — 미등록 명령은 기본적으로 MEDIUM입니다. 단순 따옴표와 일부 복합 명령 구간을 구분하며, 복잡한 문법에서도 식별한 HIGH 판정을 유지합니다. Bash 문법 전체를 해석하지 않아 오탐과 미탐이 가능합니다.
- **실행 환경** — 변수의 실제 값, 별칭(Alias), 셸 함수 본문, 명령어 치환 결과, 심볼릭 링크의 최종 경로는 확인하지 않습니다. 예상 피해는 규칙에 따른 설명입니다.
- **입력 제한** — 한 번에 한 줄만 검사합니다. 서버 입력 한도는 끝에 추가되는 줄바꿈을 포함해 4,096바이트이며, 분석기에서 처리하는 단어는 명령어 이름을 포함해 최대 256개입니다.
- **보호 범위** — 스크립트를 불러온 대화형 Bash의 지정된 Readline 제출 경로에 적용됩니다. 다른 셸, 비대화형 스크립트 내부, 별도 실행 경로까지 통제하지 않습니다.
- **승인 환경** — MEDIUM과 HIGH는 대상 패널을 보고 있는 승인 가능한 클라이언트가 하나여야 합니다. 승인 대상이 불명확하거나 기존 메뉴·모달 창 등으로 확인을 받을 수 없으면 실행을 차단합니다.

## 팀원 및 기여

| 팀원 | 담당 |
|---|---|
| [psso83](https://github.com/psso83) | C 기반 명령어 위험도 분석 모듈 개발, 명령어·옵션·경로별 분류 규칙 구현 |
| [seoyeonpark906](https://github.com/seoyeonpark906) | 경고 UI, 사용자 승인·취소, Bash Readline 연동 및 실행 제어, 최종 모듈 통합 |

## 원본 프로젝트 및 라이선스

SafeTerm은 터미널 멀티플렉서(Terminal Multiplexer) [tmux](https://github.com/tmux/tmux)를 기반으로 개발했습니다. 원본 프로젝트의 소개와 빌드 안내는 [기존 README](README)에 보존되어 있습니다.

tmux의 [COPYING](COPYING)은 ISC 라이선스 문구를 담고 있습니다. 사용·복사·수정·배포 시 저작권 및 허가 고지를 유지해야 합니다. 세부 조건과 보증 면책 내용은 [COPYING](COPYING) 및 각 소스 파일의 라이선스 고지를 확인하세요.
