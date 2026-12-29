# Green Bay Packers IoT Scoreboard

## WARNING/CAUTION - DO NOT FLASH VAPE UNIT WITH THIS FIRMWARE UNTIL AND UNLESS JUICE TANK IS EMPTIED AND VAPE COILS HAVE BEEN REMOVED. 

Repurpose of Geek Bar Pulse disposable vape machine hardware combined with an ESP8266 WiFi module to pull NFL game updates from ESPN endpoint every 30 seconds and post scoring to Geek Bar LED display.

Web server app added to Arduino sketch to enable target team selection. Arduino sketch with WiFi OTA (espn_nfl_scores_ota.ino) requires ESP-12F WeMOS D1 Mini with 4MB flash.

Upper 7-segment display shows target team score, lower shows opponent score

Geek Bar Pulse RGB LED ring instantly indicates game status:\
Blue = no score/pre-game (i.e. game scheduled for this NFL week but not yet started)\
Yellow = score tied\
Green = target team winning\
Red = target team losing

"Rocket ship" icon in center of display indicates game status:\
Blinking = pre-game (i.e. game scheduled), waiting for start\
Steady on = game in progress\
Steady off = game over/final score

Live-game quarter indicated on center 4-segment "cycle" icon (no indication during pre-game)

Possession indicated by horizontal bar below top score / above bottom score (only available during live game)

Remaining time-outs indicated on arc above and below respective team's 7-segment scoring displays (note - timeouts remaining are always 0 after game is final)

"Firmware is running" indicated by heartbeat toggles of small LED ticks next to team scoring displays

WiFi activity (every 30 seconds) indicated by "tear drop" icon below opponent team score (toggled on each received packet)


## Final build (showing week 15 final score ... Green Bay 28, Miami 7):

![Final Product](Greeb_Bay_Pakers_IoT_Scoreboard.jpg)

# Construction details:
- WiFi module (ESP-12F WeMOS D1 Mini) mounted in emptied-out juice resevoir
- 3 gold pins for vaporizing coils (GND, TB1, TB2) used for WiFi module interconnect:
	- GND
	- Vape coil mosfet drive (TB1 - PA1) controls battery power to ESP-12F WiFi module
	- Vape machine TB2 sense line (via 1k series resistor on vape machine PCB) carries serial data from WiFi module to PA3

![Internal components](geek_bar_wifi_module_1.jpg)

![Internal components](geek_bar_wifi_module_2.jpg)


Alternate WiFi module (ESP-01) with external ST KF33 LDO (note - both modules carry the same esp8266 SoC ... esp-12f has 4MB serial flash under RF shield, esp-01 has 1MB serial flash onboard)
![Internal components](alternate_esp-01_wifi_module_1.jpg)

![Internal components](alternate_esp-01_wifi_module_2.jpg)

![Internal components](alternate_esp-01_wifi_module_3.jpg)


## System Architecture
### WiFi Module:
- Alternate Arduino sketch (espn_nfl_scores_esp-01.ino) starts local web server enabling user to browse to http://scoreboard.local to select and set the target team:


![Browser App](httpscoreboard.local.jpeg)

- Arduino sketch uses wifiMulti (from ESP8266WiFiMulti.h) to automatically connect to AP with strongest signal strength from user-supplied list of SSIDs.
- Once connected, the WiFi module requests a JSON response document from ESPN's NFL scoreboard endpoint every 30 seconds via https GET request:
	- https://site.api.espn.com/apis/site/v2/sports/football/nfl/scoreboard
- JSON response is lengthy (it includes entire NFL schedule) so filtering for team-specific data is extracted and parsed directly from HTTP stream
- Parsed JSON data is packed into 12-byte protocol packet for transport to Geek Bar Pulse via UART:

| Byte # | Field | Description/Value |
|:------:|:------|:---------------------------------|
| 0 | Sync1 | 0xAA (Start of frame magic byte 1) |
| 1 | Sync2 | 0x55 (Start of frame magic byte 2) |
| 2 | GameState | 0 = No Game, 1 = Scheduled/Pre-Game, 2 = In Progress/Live, 3 = Final |
| 3 | TEAM_SCORE | Target team score (0–255, uint8_t) |
| 4 | OPP_SCORE | Opponent score (0–255, uint8_t) |
| 5 | PERIOD | Quarter (0 = Pre, 1–4 = Q1–Q4, 5 = OT) |
| 6-8 | OPP_ABBR | 3-char ASCII opponent abbreviation (e.g., 'M','I','A' or 'C','H','I') |
| 9 | LED_MODE | Pre-computed hint: 0 = Off/Idle, 1 = Winning (Green), 2 = Tie (Yellow), 3 = Losing (Red) |
| 10 | FLAGS | Bit 0: 1 if TEAM are Home (0 if Away); Bit 1: 1 if Wi-Fi/API error; Bits 2–3: TEAM_TIMEOUTS (0–3, mask (flags >> 2) & 0x03); Bits 4–5: OPP_TIMEOUTS (0–3, mask (flags >> 4) & 0x03); Bits 6–7: POSSESSION (0–2, mask (flags >> 6) & 0x03)|
| 11 | CHECKSUM | XOR checksum of Bytes 2 through 10 (b[2] ^ b[3] ^ ... ^ b[10]) |

### Geek Bar Pulse:
- WiFi module power controlled via PA1 (TB1 mosfet-driven output)
- WiFi UART packet received, processed and validated in UART HAL_UART_RxCpltCallback:
	- Validated via checksum
	- Populates game_state structure with received data
	- Sets rxPacketReady flag
- Main forever loop updates Geek Bar display with new info
- 3-position slide switch:
	- "Closed" position --> low power shutdown (essentially "Unit OFF")
		- Kills power to WiFi module
		- Shuts down display and RGB PWMs
		- ~74 uA standby current
	- "Normal" position --> game mode (essentially "Unit ON")
		- Energizes WiFi module
		- Turns on display and RGB LEDs
		- ~130 mA
	- "Pulse" position --> charging mode/display
		- Switches display to battery charge percentage and voltage
		- WiFi still active in background
		- ~130 mA
- 650mAHr lithium battery
	- ~5 hour run time on game day (from full charge)

## Hardware - ESP-12F WeMOS D1 Mini WiFi module:
![alt text](image.png)
- https://www.amazon.com/YEJMKJ-NodeMcu-Internet-Development-Compatible/dp/B0CDRK14DC/ref=sr_1_2_sspa
- https://lastminuteengineers.com/wemos-d1-mini-pinout-reference/
- MCU:
	- ESP-8266EX 32-bit 80/160MHz Wi-Fi SoC
	- 4MB serial flash (under metal can)
- 802.11 b/g/n 2.4GHz Wifi (PCB antenna)
- Onboard CH340-based USB-to-Serial (used for programming)
- Onboard 3.3v LDO regulator
- 5V input supplied directly by vape machine battery (controlled/switched by MOSFET coil drive TB1)
- Serial Tx (available on breakout pads) used for intra-system communication to Geek Bar MCU

## Alternate ESP Module

![alt text](image-1.png)

- ESP-01S
	- Same ESP-8266EX processor & 802.11 b/g/n 2.4GHz WiFi radio
	- 1MB serial flash (no OTA)
	- No USB-to-Serial (needs external USB-to-Serial adapter for programming)
		- Serial Tx output to Geek Bar processor accessible on 8-pin header
	- No onboard 3.3v LDO regulator
		- External KF33 VLDO added to carrier proto board

## SDK/IDE:
- Arduino IDE 2.3.11
	- USB-to-Serial Driver - CH340G
	- Board Manager URL (File > Preferences ... Additional Board Manager URLs)
		- https://arduino.esp8266.com/stable/package_esp8266com_index.json
	- Tools > Board > Boards Manager ...
		- Search for "ESP8266" and install the "esp8266 by ESP8266 Community" package
	- Install ArduinoJson (v7.x) by Benoit Blanchon via Arduino IDE Library Manager
	- Board selection:
		- Tools > Board ... select LOLIN(WEMOS) D1 R2 & mini (under ESP8266 Boards section)
		- For smaller ESP-01, select "Generic ESP8266 Module"


## Hardware - Geek Bar Pulse:
- MCU:
	- Puya PY32f030EK28 Cortex-M0
	- 64k Flash, 8k SRAM, 32-QFN 5x5 package
	- https://www.py32.org/en/mcu/PY32F030xx.html
- 53-LED multiplexed display
- 16 perimeter RGB LEDs
- LP4068 800 mA single-chip linear charger for single-cell Li-ion battery
- USB-C charging port (5.1k pull-downs on CC1/CC2 for USB-C PD)
	- SWD interface (SWDIO, SWCLK) routed to CC1, CC2 for external flash programming

## SDK/IDE:
- Puya PY32F0xx_Firmware-master SDK
	- HAL/LL drivers, code examples, device templates, start-up files
		- https://github.com/OpenPuya/PY32F0xx_Firmware
- Keil MDK-ARM v5.43a uVision 5 IDE
	- Puya microcontrollers natively supported in latest version
	- Pack Installer selection - PY32F0 Series (Puya::PY32F0x_DFP)
	- Run Time Environment (RTE) setup:
		- Select CMSIS Core
		- Don't select the Device Startup checkbox ... Puya's SDK erroneously loads the PY32F031 startup file along with PY32F030 which causes compiler errors
		- Manually copy and add the correct startup and system files to project:
			- PY32F0xx_Firmware-master\Drivers\CMSIS\Device\PY32F0xx\Source\arm\startup_py32f030x8.s
			- PY32F0xx_Firmware-master\Drivers\CMSIS\Device\PY32F0xx\Source\system_py32f0xx.c
- PY32F0xx_HAL_Driver folder:
	- Files copied from downloaded SDK to uVision project directory and added to project
- Template files added to project folder and project:
	- PY32F0xx_Firmware-master\Templates\PY32F030xx_Templates\Src:
		- main.c, py32f0xx_hal_msp.c, py32f0xx_it.c
	- PY32F0xx_Firmware-master\Templates\PY32F030xx_Templates\Inc:
		- main.h, py32f0xx_hal_conf.h, py32f0xx_it.h
- Options for Target_1:
	- Device - PY32F030x8
	- Software Pack - Puya::PY32F0xx_DFP@1.2.8
	- C/C++ tab:
		- Defines: USE_HAL_DRIVER, PY32F030x8
			- Device aliases defined in PY32F0xx_Firmware-master\Drivers\CMSIS\Device\PY32F0xx\Include\py32f0xx.h
			- HAL defines in PY32F0xx_Firmware-master\Drivers\PY32F0xx_HAL_Driver\Inc\py32f0xx_hal_def.h
		- Include paths:
			- .\Core\Inc
			- C:\PY32F0xx_Firmware-master\Drivers\PY32F0xx_HAL_Driver\Inc
	- Debug:
		- J-LINK / J-TRACE Cortex
			- SWD, 5MHz (lower if difficulty connecting to target)
			- Flash download tab:
				- Check box "Reset and Run"
- Debug probes:
	- Segger J-Link Plus + Segger J-Link Commander v9.78, J-Flash v9.78
		- Closely integrated with Keil uVision (works reliably for programming and debug)
		- VTRef voltage of target inaccessible on sealed unit:
			- PY32f030EK28 runs directly from battery which varies from ~3.3-4.2
			- Either connect an external 3.3V supply to VTRef or use J-Link Commander to set VTRef:
				- Syntax - VTREF <Value[mV]>
					- Set fixed value for VTref on J-Link (0 == Auto detection).
					- Value[mV]	Value, VTref is supposed to be set to in millivolt.
				- Example --> VTREF 3300
	- ST-Linkv2 (not tested or used)
	- RP2040 Pi Pico (debugprobe_on_pico.uf2) + OpenOCD
		- https://github.com/raspberrypi/debugprobe/releases
		- https://www.visualmicro.com/page/Creating-a-Raspberry-Pi-Debug-Probe-(CMSIS-DAP).aspx
	

## Program/Debug Wiring:
![J-Link Setup](JLink_setup_1.jpg)
![J-Link Setup](JLink_setup_2.jpg)
- SWD interface exposed on USB-C charging port (CC1/CC2)
	- USB Type-C breakout board provides debugger access:
	- SWDIO - PA13, SWCLK - PA14 (A5 / B5 on breakout)
		- https://www.amazon.com/clp/B0BWXKV8DB
		- ![USB-C Breakout](USB_Type-C_full_breakout_board.jpg)
	- USB-C is reversible so A5 / B5 can be swapped to match SWD lines
- NOTE -> Normal state of unit is in deep sleep (or stop), SWD interface is normally unavailable. Slide switch wakes unit and provides small connect window. Can also plug in charger to wake unit and open another connect window/opportunity.
- See schematic for feature element mapping (i.e. RGB LEDs, display, etc)
	- https://github.com/schlae/VapeRE/tree/main/BD0027
- Perimeter RGB LEDs (16 tri-color smt LEDs, each color driven by FET):
	- Red - PA5
	- Green - PA4
	- Blue - PA2
- Charging indicator from LP4068 Li-Ion controller - PF1
- Charge current programming output - PF0
- Slide switch - PA7 (pulls low in one position, high in remaining two ... use ADC to resolve position)
- LED matrix (53 display elements/LEDs)
	- 7 x 8 matrix
	- Refer to leds.h for mapping
- MOSFET coil drives
	- TB1 - PA1, Sense input PA6
	- TB2 - PA0, Sense input PA3
- Microphone (puff sensor) input - PF3

## Peripheral setup:
- LED matrix timer - TIM16 (auto-reload mode, 1.6 ms interrupt)
- RGB LED PWM:
	- Red   (PA5) TIM3_CH2 (AF13)
	- Green (PA4) TIM3_CH3 (AF13)
	- Blue  (PA2) TIM3_CH1 (AF13)
- WiFi module power control ... TB1 MOSFET coil drive:
	- PA1
- USART1 ... re-purpose TB2 sense input (PA3) via AF registers:
	- Rx-only (UART_MODE_RX)
	- PA3 (AF1)
- Program/Debug - SWD ... PA13 (SWDIO)/PA14 (SWDCK)


 
