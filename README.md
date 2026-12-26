# ARINC 653 APEX on Raspberry Pi Pico 2

A small partitioned real-time system for the Raspberry Pi Pico 2 (RP2350, Cortex-M33), built on
FreeRTOS and modelled on ARINC 653. Four application partitions are isolated from each other in
**time** and **memory**, talk only through APEX ports, and are watched by a Health Monitor that
detects faults and restarts the partition that caused them.

[![Latest release](https://img.shields.io/github/v/release/Mali03/Arinc653-APEX-Pico)](https://github.com/Mali03/Arinc653-APEX-Pico/releases/latest)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Board: Raspberry Pi Pico 2](https://img.shields.io/badge/board-Raspberry%20Pi%20Pico%202-c51a4a.svg)](#hardware)
[![Pico SDK 2.3.1](https://img.shields.io/badge/Pico%20SDK-2.3.1-c51a4a.svg)](#building)
[![RTOS: FreeRTOS](https://img.shields.io/badge/RTOS-FreeRTOS-green.svg)](src/lib/FreeRTOS-Kernel)

![The system on a breadboard: target Pico 2, MPU6050 sensor, SD card module and a second Pico 2 as debug probe](docs/Hardware.jpeg)

*From left to right: the target Pico 2, the MPU6050, the SD card module, and a second Pico 2 used as the debug probe.*

> [!WARNING]
> This is a university course project written to demonstrate ARINC 653 principles. It is **not
> airworthy**, has not been through DO-178C or any other certification process, and must not be used
> in a safety-critical system.

## Features

- **Time partitioning:** a static schedule (100 ms major frame, 10 ms minor frame) driven by a hardware timer alarm
- **Memory partitioning:** separate RAM regions enforced by the Cortex-M33 MPU, with three partitions running unprivileged
- **APEX ports:** sampling and queuing ports, with every access checked by the kernel through SVC calls
- **Health Monitor:** a configurable event-to-action table, partition restart, and a watchdog
- **Fault injection:** six kinds of real fault triggered from the serial console, plus an automated 120-fault campaign
- **Validated configuration:** one JSON file, checked at build time and protected by a CRC-32 at boot

## Contents

- [Quick start](#quick-start)
- [How it works](#how-it-works)
- [Hardware](#hardware)
- [Building](#building)
- [Flashing](#flashing)
- [Serial console](#serial-console)
- [Fault injection](#fault-injection)
- [Other tests](#other-tests)
- [Host tools](#host-tools)
- [SD card log format](#sd-card-log-format)
- [Configuration](#configuration)
- [Partition API](#partition-api)
- [Project structure](#project-structure)
- [Measured results](#measured-results)
- [Known limitations](#known-limitations)
- [License](#license)

## Quick start

1. Wire the board as shown in [Hardware](#hardware).
2. **Check your MPU6050.** The driver accepts only modules whose `WHO_AM_I` register reads `0x70`, as
   many clones do. For a genuine MPU6050, set `MPU6050_WHO_AM_I_VALUE` to `0x68` in
   [`src/drivers/mpu6050.h`](src/drivers/mpu6050.h).
3. Install [VS Code](https://code.visualstudio.com/) with the **Raspberry Pi Pico** extension, then clone the repository:

   ```sh
   git clone https://github.com/Mali03/Arinc653-APEX-Pico.git
   ```

4. Open the `src` folder in VS Code and click **Compile**.
5. Hold **BOOTSEL** while plugging in the Pico 2, then copy `src/build/src.uf2` to the USB drive that appears.
6. Open the serial port at **115200 baud, 8N1**. After about two seconds you should see the boot
   messages, followed by 100 lines of sensor data per second.

> [!TIP]
> To skip building, download a ready-made `.uf2` from the
> [releases page](https://github.com/Mali03/Arinc653-APEX-Pico/releases) and start at step 5. These images
> support only sensors that read `0x70`. Fault injection needs the file ending in `-test`.

Then type `health` and press Enter, or break something on purpose with `inj 1 P2`.

> [!NOTE]
> The firmware and the host tools print their messages in Turkish. Sample output below is left
> untranslated and some lines are omitted. There is a [glossary](#glossary-of-console-output) of the terms you need.

## How it works

| Partition | Job | Mode | Peripherals |
|---|---|---|---|
| **P1_SENSOR** | Reads the MPU6050 at 100 Hz | unprivileged | I2C1 |
| **P2_PROC** | Applies a 4-sample moving average | unprivileged | none |
| **P3_COMM** | Writes samples as CSV, and kernel messages, to the UART | unprivileged | UART0 |
| **P4_LOGGER** | Writes Health Monitor events and one sample per second to the SD card | privileged ([why](#known-limitations)) | SPI0, SIO |

```mermaid
flowchart LR
    MPU[MPU6050] -->|I2C1| P1[P1_SENSOR]
    P1 -->|SENSOR_SAMPLE| P2[P2_PROC]
    P2 -->|PROC_DATA| P3[P3_COMM]
    P2 -->|SD_SAMPLE| P4[P4_LOGGER]
    K[Kernel + Health Monitor] -->|CONSOLE| P3
    K -->|HM_LOG| P4
    P3 -->|UART0| PC[Serial terminal]
    P4 -->|SPI0| SD[SD card]
```

### Time partitioning

Every 10 ms minor frame has the same four windows:

```
 0 ms      2 ms      4 ms      6 ms                 10 ms
  |---P1----|---P2----|---P3----|--------P4----------|
```

A TIMER1 alarm marks each window boundary. When a window ends, its partition is suspended even if it is
still working. Each partition also has a **period** in which it must finish its job: 10 ms for P1–P3 and
100 ms for P4. A job that misses the end of its period is reported as `TIME_OVERRUN`. P1–P3 have one
window per period, while P4 can spread its work over ten.

### Memory partitioning

Each partition has its own RAM region. For P1–P3 the MPU (PMSAv8) allows only:

- read and write access to their own region and the peripherals assigned to them
- read access to flash, to the SDK code that runs from RAM, and to a 32-byte window of TIMER0 for reading the time

Any other access raises a hardware fault, reported as `MEM_VIOLATION`. A stack limit (PSPLIM) with a
128-byte guard band below it catches stack overflows, which are reported the same way.

### Communication

Partitions exchange data only through APEX ports. Port buffers live in kernel memory. The SVC handler
copies the data, identifies the caller itself, and checks both its permission and its buffer addresses.

### Health Monitor

| Event | Raised when | Action |
|---|---|---|
| `MEM_VIOLATION` | A partition makes a forbidden access or overflows its stack | `RESTART` |
| `TIME_OVERRUN` | A job misses the end of its period | `LOG` |
| `PORT_UNAUTH` | A partition uses a port it has no right to | `LOG` |
| `I2C_ERROR` | Three sensor reads in a row fail | `LOG` |
| `SENSOR_MISSING` | The MPU6050 could not be initialised | `LOG` |
| `SD_MISSING` | The SD card could not be initialised | `LOG` |
| `SD_ERROR` | Writing to the SD card failed while running; logging stops until the board is reset | `LOG` |

- **`RESTART`** rebuilds the partition at the start of its own next window, so the others keep their
  schedule. Its memory is reset and its initialisation runs again.
- **Repeated faults:** the third restart request within 10 major frames (1 second) **disables** the partition until the board is reset.
- **Watchdog:** set to 200 ms and fed once per major frame. If the kernel locks up, the board resets.
- **Safe state:** on an unrecoverable error everything stops and the UART repeats
  `[FATAL] Guvenli durum: kod=N (...)`. See the [error codes](#corrupted-configuration-test).

### Partition states

![UML state machine of a partition: DORMANT, RUNNING, WAITING, PREEMPTED, STOPPED and DISABLED](docs/Partition_States.png)

- **Active** only groups three states in the diagram; it is not a state in the code.
- A **stopped** partition is rebuilt in its own next window if the Health Monitor action was `RESTART`.
  After `STOP` it stays stopped.
- A **disabled** partition stays off until the board is reset.

The diagram was drawn in Enterprise Architect; the editable model is [`docs/Partition_States.eap`](docs/Partition_States.eap).

Identifiers such as FR-4.6.7, NFR-E-03 and K-04, in the code and below, refer to the project's
[requirements document](docs/24181616700_mehmetAliGunalay_isterler.pdf) (in Turkish).

## Hardware

- Raspberry Pi Pico 2
- MPU6050 module (GY-521)
- SPI SD card module and a FAT32-formatted microSD card
- USB-to-serial adapter, **or** a debug probe with a UART. A second Pico running the
  [debugprobe](https://github.com/raspberrypi/debugprobe) firmware gives you both SWD and UART.

![Breadboard wiring of the Pico 2, MPU6050, SD card module and a second Pico used as debug probe](docs/Sema.png)

| Module | Signal | Pico 2 |
|---|---|---|
| UART0 | TX → adapter RX | GP0 |
| | RX ← adapter TX | GP1 |
| MPU6050 (I2C1, 400 kHz) | SDA | GP26 |
| | SCL | GP27 |
| | VCC | 3V3 (pin 36) |
| SD card (SPI0, 1 MHz) | MISO | GP16 |
| | CS | GP17 |
| | SCK | GP18 |
| | MOSI | GP19 |
| | VCC | 5 V in the diagram (the probe's VBUS); see the note below |

Connect the grounds of all modules together.

> [!IMPORTANT]
> The SD module in the diagram has its own voltage regulator and is powered from **5 V**. If your module
> has no regulator, power it from **3V3** instead: 5 V would damage the card.

If you use a second Pico as the probe:

| Probe | Target Pico 2 |
|---|---|
| GP2 | SWCLK |
| GP3 | SWDIO |
| GP4 (UART TX) | GP1 |
| GP5 (UART RX) | GP0 |
| VSYS, GND | VSYS, GND |

See also the [Pico 2 pinout](docs/Pico2%20Pinout.png) and the [probe connection](docs/Picoprobe%20Connection.png).

If the sensor or the SD card is missing, the system still boots and reports the event. Without the
sensor there are no CSV lines.

## Building

You need Pico SDK **2.3.1**, Arm GNU Toolchain **15.2.Rel1**, CMake, Ninja and Python 3. The Raspberry Pi
Pico extension installs the SDK and toolchain under `~/.pico-sdk`, where the build finds them
automatically. FreeRTOS and the SD card library are included in the repository, so there are no submodules to fetch.

In VS Code, open `src` and click **Compile**. On the command line, with `cmake` and `ninja` on your `PATH`:

```sh
cd src
cmake -S . -B build -G Ninja
cmake --build build
```

This produces `src/build/src.elf` and `src/build/src.uf2`. If you don't use the extension, set
`PICO_SDK_PATH` to your SDK and put the Arm toolchain on your `PATH`.

### Build options

| Option | Default | Meaning |
|---|---|---|
| `APEX_TEST_BUILD` | `ON` | Includes the fault injection (`inj`) and watchdog test (`hang`) commands |
| `APEX_CSV_HZ` | `100` | CSV lines per second on the UART; must divide 100. Sampling stays at 100 Hz |
| `APEX_CORRUPT_CFG_TEST` | `OFF` | Writes a wrong CRC into the image to test the safe state |

The default is a test build. For a **production build** without fault injection:

```sh
cd src
cmake -S . -B build-prod -G Ninja -DAPEX_TEST_BUILD=OFF
cmake --build build-prod
```

The project's own sources are compiled with `-Wall -Wextra -Werror`, so any warning stops the build. So
does an invalid [`system.json`](#configuration).

## Flashing

**BOOTSEL (no probe needed):** hold the BOOTSEL button while connecting USB, then copy
`src/build/src.uf2` to the `RP2350` drive. The board restarts by itself.

**VS Code:** click **Run** (USB, BOOTSEL mode) or **Flash** (SWD probe).

**OpenOCD (SWD probe),** from the repository root, in Git Bash on Windows:

```sh
OCD=~/.pico-sdk/openocd/0.12.0+dev
"$OCD/openocd" -s "$OCD/scripts" -f interface/cmsis-dap.cfg -f target/rp2350.cfg \
  -c "adapter speed 5000" \
  -c "init; halt; mww 0x400d8000 0" \
  -c "program src/build/src.elf verify reset exit"
```

`mww 0x400d8000 0` turns the watchdog off first. Otherwise it can reset the board while it is being
programmed, and the next boot may wrongly report a watchdog reset.

## Serial console

Use any serial terminal (PuTTY, Tera Term, the VS Code Serial Monitor) at **115200 baud, 8N1**. End each
command with Enter.

A normal boot looks like this:

```
[    2000] Sistem baslatiliyor
[    2000] Yapilandirma dogrulandi: 4 partition, major frame 100 ms, minor frame 10 ms, CRC=0xFBC4AE8C
[    2012] FreeRTOS baslatiliyor
[    2112] [P1] MPU6050 hazir (kod=0)
[    2240] [P4] SD log hazir, boot=43
[    2240] Zaman tablosu basliyor: 40 olay / 100 ms major frame
[    2249] -0.002,0.005,1.052,-1.2,2.4,-0.4
[    2259] -0.002,0.003,1.049,-1.3,2.3,-0.2
```

The number in brackets is milliseconds since boot. Each CSV line holds the averaged acceleration
`ax,ay,az` in g and angular rate `gx,gy,gz` in °/s. Every 10 seconds a timestamped
`durum:` line reports the major frame count, the number of Health Monitor events, and any dropped output.

### Commands

| Command | Build | What it does |
|---|---|---|
| `timing` | all | Reports windows, start jitter, overruns and switch time |
| `health` | all | Reports events, SD records, and each partition's state, violations and restarts |
| `ports` | all | Reports each port's fill level, operations, full-queue errors and unauthorised accesses |
| `inj <1-6> <P1-P4>` | test | [Injects a fault](#fault-injection) |
| `hang` | test | Locks up the kernel to [test the watchdog](#watchdog-test) |

<details>
<summary><b>Example: <code>timing</code></b> (after about 104 seconds)</summary>

```
---- timing: major=1041, minor 10 ms / major 100 ms ----
part  periyot  pencere   ort_us  max_us  >100us  asim
P1    10 ms      10414       18      91      0     0
P2    10 ms      10414       21      35      0     0
P3    10 ms      10413       21      32      0     0
P4   100 ms      10413       21      36      0     0
gecis_max=79 us, kesme_gecikme_max=12 us, kacirilan_alarm=0, sapma>100us toplam=0
```

`ort_us` and `max_us` are the average and maximum delay between a window's planned and actual start. The target is at most 100 µs.

</details>

<details>
<summary><b>Example: <code>health</code></b> (after a 120-fault campaign)</summary>

```
---- health: olay=122, kayip=0, hm_log_atilan=0 ----
uart_atilan=0, klog_atilan=0, sd_hm_kaydi=122
yeniden baslatma: olay->kurulum max=10007 us, kurma isi max=177 us
P1 P1_SENSOR  WAITING   yetkisiz    ihlal=26 son=0x20060080 yb=26
P2 P2_PROC    WAITING   yetkisiz    ihlal=26 son=0x20064080 yb=26
P3 P3_COMM    WAITING   yetkisiz    ihlal=23 son=0x20068080 yb=23
P4 P4_LOGGER  WAITING   ayricalikli ihlal=5 son=0x2006C080 yb=5
```

With an SD card present, `sd_hm_kaydi` should equal `olay`: every event reached the card. Partition
states are `DORMANT`, `RUNNING`, `WAITING`, `PREEMPTED`, `STOPPED` and `DISABLED`.

</details>

### Glossary of console output

| Output | Meaning |
|---|---|
| `periyot`, `pencere` | period, number of windows |
| `asim` | overruns: jobs that missed the end of their period |
| `gecis_max` | longest partition switch |
| `kesme_gecikme_max` | longest interrupt latency |
| `kacirilan_alarm` | missed timer alarms |
| `sapma` | start jitter |
| `olay`, `hm_olay` | Health Monitor events |
| `kayip` | events lost because the queue was full |
| `atilan` (`uart_`, `klog_`, `hm_log_`) | dropped output or messages |
| `sd_hm_kaydi` | Health Monitor events written to SD |
| `ihlal`, `son` | memory violations, address of the last one |
| `yb`, `yeniden baslatildi` | restarts, restarted |
| `yetkisiz`, `ayricalikli` | unprivileged, privileged |
| `detay` | event detail |
| `DEVRE DISI` | disabled |
| `gecersiz komut` | invalid command |
| `SONUC: GECTI` / `KALDI` | result: passed / failed (host tools) |

## Fault injection

In a test build, `inj` makes a partition commit a real fault. The code runs in the target partition's
own context and really does the forbidden operation, so catching it is up to the MPU, the kernel and
the Health Monitor.

| Type | Name | What the partition does | Expected event | Targets |
|---|---|---|---|---|
| **1** | `MEM_WRITE_KERNEL` | Writes to the configuration table in kernel RAM | `MEM_VIOLATION` | P1–P3 |
| **2** | `MEM_READ_OTHER` | Reads the next partition's RAM | `MEM_VIOLATION` | P1–P3 |
| **3** | `EXEC_XN` | Executes code from its own non-executable stack | `MEM_VIOLATION` | P1–P3 |
| **4** | `STACK_OVERFLOW` | Recurses until the stack runs out | `MEM_VIOLATION` | P1–P4 |
| **5** | `TIME_OVERRUN` | Stays in a busy loop for three periods | `TIME_OVERRUN` | P1–P4 |
| **6** | `PORT_UNAUTH` | Sends to `HM_LOG`, which only the kernel may write | `PORT_UNAUTH` | P1–P4 |

Types 1–3 are refused for P4 because it is privileged and not restricted by the MPU.

### Injecting a single fault

Type `inj 1 P2` in the console:

```
[    4073] [INJ] #2 MEM_WRITE_KERNEL -> P2
[    4093] [HM] P2 yeniden baslatildi (#1, olaydan 9975 us sonra)
[    4093] [HM] P2 MEM_VIOLATION -> RESTART (detay=0x200027AC, inj=#2)
```

- **`[INJ] #2`:** the command was accepted as injection number 2.
- **`[HM] ... MEM_VIOLATION -> RESTART (... inj=#2)`:** the Health Monitor caught it. The number must match
  the `[INJ]` line; `inj=#0` means the event did not come from an injection.
- **`yeniden baslatildi (#1, olaydan 9975 us sonra)`:** first restart of P2, rebuilt 9975 µs after the fault.

Memory faults also print an `[MPU] P2 ihlal: ...` line, not shown here, with the fault type, address and
program counter. The order of these lines can vary slightly.

`detay` depends on the event:

| Fault | `detay` |
|---|---|
| Memory access (types 1–3) | Address of the violation |
| Stack overflow (type 4) | Stack limit |
| Time overrun (type 5) | Milliseconds since the schedule started |
| Unauthorised port (type 6) | Port number |

For `SD_ERROR`, `detay` is `5` for a failed write and `6` for a failed flush.

Afterwards, `health` should show one more violation and restart (types 1–4), and `timing` should show no
late windows. A type 5 fault raises `asim` only for its target.

**Things to know**

- **Space out faults on the same partition.** Three restarts within one second disable it until the next
  reset. To test that rule, send the same command three times within a second.
- **One pending fault per partition.** Sending another too early is refused with
  `bu partition icin bekleyen enjeksiyon var`.
- **Expect short gaps in the CSV stream.** Restarting P1 stops new samples for at least 100 ms while the
  sensor is initialised again. A type 5 fault on P1 costs about three periods.

### Automated campaign

[`inject_campaign.py`](src/tools/inject_campaign.py) sends 20 faults of each type (120 in total), records
the UART output and evaluates it. It takes about 50 seconds and needs `pyserial`.

```sh
pip install pyserial
cd src
python tools/inject_campaign.py COM4 --log campaign.txt
```

> [!IMPORTANT]
> **Reset the board first,** and don't send any `inj` command before the campaign. The script expects
> injection numbers to start at 1. Also close your serial terminal, since only one program can use the port.

| Option | Default | Meaning |
|---|---|---|
| `--per-type` | `20` | Faults of each type |
| `--gap` | `0.35` | Seconds between faults |
| `--boot-wait` | `3.0` | Seconds to wait before starting |
| `--log` | none | File for the raw UART output |

It passes if every fault produced the expected event with the right number, every `RESTART` really
happened, no partition ended up stopped or disabled, every event reached the SD card, and no window
started late.

<details>
<summary><b>Example result</b></summary>

```
Tur                       gonderilen  yakalanan
1 cekirdek RAM yazma              20         20
2 baska partition okuma           20         20
3 XN calistirma                   20         20
4 stack tasmasi                   20         20
5 sure asimi                      20         20
6 yetkisiz port                   20         20

Partition  RESTART-eylemi  yeniden-kurulum  durum      ihlal
P1                     26               26  WAITING       26
P2                     26               26  WAITING       26
P3                     23               23  WAITING       23
P4                      5                5  WAITING        5

HM olay=122, kayip=0, hm_log_atilan=0, SD'ye yazilan=122

SONUC: GECTI
```

The columns of the first table are faults sent (`gonderilen`) and caught (`yakalanan`).

</details>

## Other tests

### Watchdog test

In a test build, type `hang`. The kernel disables interrupts and loops forever, and the watchdog resets
the board after 200 ms. The next boot reports:

```
Onceki reset: watchdog zaman asimi (zamanlayici kilitlendi)
```

If the reset interrupts a sensor read, the MPU6050 can hold the I2C bus. The driver frees the bus the next
time it starts, so the sensor recovers without a power cycle.

The watchdog pauses while a debugger halts the board, so stepping through code does not cause resets.

### Corrupted configuration test

```sh
cd src
cmake -S . -B build-crc -G Ninja -DAPEX_CORRUPT_CFG_TEST=ON
cmake --build build-crc
```

Flash `build-crc/src.uf2`. The board detects the CRC mismatch at boot and enters the safe state with
`kod=1`. Flash the normal image again afterwards.

| Code | Meaning |
|---|---|
| `1` | Configuration CRC mismatch |
| `2` | Malformed configuration |
| `3` | Configuration exceeds compiled limits |
| `10` | Scheduler error |
| `11` | Health Monitor error |
| `12` | Hardware fault that cannot be attributed to a partition |

### Endurance test

Records at least 1000 major frames (100 seconds) and checks the timing:

```sh
cd src
python tools/capture_uart.py COM4 110 --out endurance.txt --cmd 105:timing
python tools/analyze_timing.py endurance.txt
```

An occasional [P4 overrun](#known-limitations) makes this check fail. If only P4 shows a value in the
`asim` column, repeat the run.

### Unit tests

The configuration validator and the analysis scripts have 40 unit tests that need no hardware:

```sh
cd src
python -m unittest discover -s tools/tests -v
```

## Host tools

Run all scripts from `src`. They need Python 3.8 or newer; the two that use the serial port also need
`pyserial`. If `python` is not found on Windows, use `py`. The validator, analysis scripts and campaign
exit with 0 on success and 1 on failure.

| Script | Purpose |
|---|---|
| [`validate_config.py`](src/tools/validate_config.py) | Validates `system.json` and generates the configuration table; runs on every build |
| [`capture_uart.py`](src/tools/capture_uart.py) | Records UART output and sends commands at given times |
| [`analyze_timing.py`](src/tools/analyze_timing.py) | Checks timing and CSV output in a UART recording |
| [`analyze_log.py`](src/tools/analyze_log.py) | Checks an SD log, optionally against a UART recording |
| [`inject_campaign.py`](src/tools/inject_campaign.py) | Runs the [fault injection campaign](#automated-campaign) |

**`capture_uart.py`** records for the given number of seconds. `--cmd <second>:<command>` can be repeated:

```sh
python tools/capture_uart.py COM4 110 --out run.txt --cmd 50:timing --cmd 108:health
```

**`analyze_timing.py`** uses the last `timing` report in the recording:

```sh
python tools/analyze_timing.py run.txt [--min-major 1000] [--jitter-us 100] [--switch-us 100] [--allow-overruns]
```

It checks the number of major frames, jitter, switch time, missed alarms, overruns, the CSV rate, and
unexpected resets. Use `--allow-overruns` for recordings with injected faults. It expects the default
`APEX_CSV_HZ=100`.

**`analyze_log.py`** checks the format, timestamps and sample rate of an SD log. With `--uart` it also
checks that every event in a recording of the **same run** reached the card:

```sh
python tools/analyze_log.py D:/log_0042.csv --uart campaign.txt
```

## SD card log format

Each boot creates a new file in the root of the card (`log_0001.csv`, `log_0002.csv`, ...). Older files are kept.

```
tick_us,partition,event,level,action,data
2235962,SYS,BOOT,INFO,LOG,boot=45
3147205,P2_PROC,SAMPLE,INFO,LOG,seq=91 az=1.050
3747087,P1,MEM_VIOLATION,ERROR,RESTART,t_us=3701167 detail=536881068 seq=1
```

| Field | Meaning |
|---|---|
| `tick_us` | When the record was written, in µs since boot |
| `partition` | Source: `SYS`, `P2_PROC` (samples), `P1`–`P4` or `KERNEL` (Health Monitor events) |
| `event` | `BOOT`, `SAMPLE` or a Health Monitor event |
| `level` | `INFO`, `WARN`, `ERROR` or `FATAL` |
| `action` | Health Monitor action |
| `data` | Samples: sequence number and `az`. Events: time of the event (`t_us`), `detail` in decimal, injection number (`seq`) |

Health Monitor events are flushed to the card in the same P4 period in which they are written. Samples
are flushed every 10 records, so cutting the power can lose up to about 10 seconds of them.

## Configuration

[`src/config/system.json`](src/config/system.json) defines the whole static system: frame lengths,
partitions and their memory, the schedule, the ports and the Health Monitor table. For example, to
restart a partition when it overruns, change this line and rebuild:

```json
{ "event": "TIME_OVERRUN",  "action": "RESTART" },
```

Actions are `LOG`, `RESTART` and `STOP`, which halts the partition. Events you leave out default to `LOG`.

The build fails if the configuration breaks a rule, including:

- windows must not overlap, and every partition needs a window in each of its periods
- the major frame must be a multiple of the minor frame
- there can be at most 4 partitions, with 32-byte aligned memory regions that do not overlap
- port names, sources, destinations and sizes must be valid
- a privileged partition must give a reason (`privileged_reason`)

The error names the broken rule. Here, for instance, the windows of P1 and P2 overlap:

```
[HATA] Zamanlama tablosu dogrulanamadi
  Kural    : partition pencereleri cakisiyor
  Partition: P1 [0-2 ms], P2 [1-3 ms]
Derleme durduruldu (hata kodu != 0)
```

A valid configuration is compiled into the image with a CRC-32, which is checked again at boot.

## Partition API

Partitions use only the functions in [`src/apex/apex.h`](src/apex/apex.h):

| Function | Purpose |
|---|---|
| `apex_periodic_wait` | Finish this period's job and wait for the next period |
| `apex_get_time` | Time since boot in µs |
| `apex_partition_id` | ID of the calling partition |
| `apex_get_port` | Look up a port by its name in `system.json` |
| `apex_write_sampling`, `apex_read_sampling` | Write or read the latest value of a sampling port |
| `apex_send_queuing`, `apex_receive_queuing` | Send or receive a message on a queuing port (FIFO) |
| `apex_report_error` | Report an application error to the Health Monitor |

None of the port calls block. They return `APEX_OK` or an error: queue full, no message, invalid length,
unauthorised, stale data, invalid parameter, or unknown port.

## Project structure

```
docs/            reports (Turkish), wiring diagram, pinout
src/
  main.c         boot sequence
  apex/          partition API and fault injection code
  config/        system.json, FreeRTOSConfig.h, linker script fragments
  drivers/       MPU6050, SD log, UART
  kernel/        scheduler, MPU, SVC, ports, Health Monitor, console, safe state
  lib/           FreeRTOS-Kernel, no-OS-FatFS-SD-SPI-RPi-Pico
  partitions/    P1 to P4
  tools/         configuration validator, test and analysis scripts, unit tests
```

## Measured results

Measured on a Pico 2 with a test build:

| Measurement | Result | Target |
|---|---|---|
| Window start jitter (1041 major frames) | max 91 µs | ≤ 100 µs |
| Partition switch time | max 79 µs | ≤ 100 µs |
| Overruns / missed alarms (endurance test) | 0 / 0 | 0 |
| CSV output | 100 Hz, no loss in 11009 samples | 100 Hz |
| Injected faults caught (6 types × 20) | 120 / 120 | 120 / 120 |
| Health Monitor events written to SD | 122 / 122 | all |
| Fault to partition rebuilt | about 10 ms | ≤ 1 major frame |
| Work to rebuild a partition | max 177 µs | — |
| SD samples over 49 minutes | 2934 records, 1.00 Hz | 1 Hz |

Jitter and switch time exclude the work of rebuilding a partition, which is measured separately and uses
that partition's own window.

## Known limitations

- **P4 is privileged (K-04).** The SD card driver uses DMA, SDK semaphores and FreeRTOS event groups, so
  the MPU cannot confine P4.
- **Partition initialisation is privileged.** Drivers are set up in privileged mode, at boot and after a
  restart. P1–P3 then drop to unprivileged mode.
- **P4 occasionally overruns.** SD card write delays made it miss its 100 ms period 11 times in a
  49-minute run. The event is only logged, and the other partitions keep their windows.
- **Use a good SD card.** One unbranded card stopped mounting after a reset on two occasions: it returned an
  empty first sector until its power was disconnected, and once it also lost its most recent logs. The cause
  appears to be the card itself, but this has not been confirmed with a second card. The rest of the system
  keeps running and reports `SD_MISSING`, but nothing is logged. To recover, unplug all USB cables for about
  10 seconds.
- **One core.** Only core 0 of the RP2350 is used.
- **No simulator.** The firmware runs only on real hardware.

## License

Released under the [MIT License](LICENSE). The bundled libraries keep their own licenses:

- [FreeRTOS-Kernel](src/lib/FreeRTOS-Kernel/LICENSE.md): MIT
- [no-OS-FatFS-SD-SPI-RPi-Pico](src/lib/no-OS-FatFS-SD-SPI-RPi-Pico/LICENSE): Apache 2.0, including [FatFs](src/lib/no-OS-FatFS-SD-SPI-RPi-Pico/FatFs_SPI/ff15/LICENSE.txt) under its own license
