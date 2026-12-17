# Описание платы (Digispark / ATtiny85)

Файл составлен по фото `IMG_20261217_154035.jpg`, опросу USB и проверке
прошивки HID-клавиатуры.

## Тип платы

**Digispark-совместимая плата на ATtiny85** (клона платы Digispark
Kickstarter/Model A с LED на P1).

Основные признаки:

- микроконтроллер **ATtiny85** в 8-выводном корпусе SOIC (маркировка на фото
  не читается), 8 КБ Flash, 512 Б SRAM, 512 Б EEPROM;
- тактовая частота **16.5 МГц** от внутреннего PLL — штатный режим Digispark
  для программного USB (V-USB);
- USB-разъём сделан в виде дорожек прямо на печатной плате;
- на плате установлен линейный стабилизатор **ST 78M05** (5 В, SOT-223),
  площадки **5V / GND / VIN**;
- выведены 6 GPIO-площадок **P0–P5** (PB0–PB5);
- резисторы **680** (68 Ом) на линиях USB D+/D− — схема V-USB;
- резисторы **102** (1 кОм), светодиод, диод и конденсатор в обвязке;
- **светодиод подключён к P1 (PB1)**, активный уровень — высокий
  (проверено: HID LED-отчёт с Caps Lock зажигает светодиод).

Это не Digispark Pro (там ATtiny167) и не вариант Model B (там LED на P0).

## USB-идентификация

- В режиме загрузчика (micronucleus): `16d0:0753`, low-speed USB,
  `bcdDevice 2.02`, окно загрузчика ~5–6 секунд после подключения.
- В рабочем режиме с текущей прошивкой: `16c0:27db`
  (`digistump.com Digispark Keyboard`), low-speed USB.
- Класс устройства: HID (интерфейс class 3, subclass 1 boot, protocol 1
  keyboard).
- В Linux создаётся `/dev/input/by-id/usb-digistump.com_Digispark_Keyboard-event-kbd`
  и LED-классы `/sys/class/leds/inputN::capslock` (в момент проверки — `input37`).

## Текущая прошивка

Скетч: `digispark_caps_keyboard/` (V-USB + собственная реализация HID).

- HID report descriptor 63 байта;
- входной отчёт клавиатуры 8 байт (modifiers, reserved, 6 keycodes);
- выходной отчёт LED 1 байт;
- бит Caps Lock (`0x02`) управляет светодиодом на P1 (PB1);
- клавиши сама плата не отправляет (отчёт нулевой), только обрабатывает
  LED-отчёты хоста.

Проверка:

- запись `1` в `/sys/class/leds/input37::capslock/brightness` зажигает LED;
- после этого системный триггер `kbd-capslock` сбрасывает LED обратно в
  соответствии с реальным состоянием Caps Lock (сейчас выключен);
- принудительное удержание работает при переводе триггера в `none`.

## Прошивка

```bash
cd /home/damir/p/tumb/digispark_caps_keyboard
micronucleus --run out/digispark_caps_keyboard.ino.hex
```

Компиляция:

```bash
arduino-cli compile \
  --fqbn 'ATTinyCore:avr:attinyx5:chip=85,clock=16pll' \
  --build-property compiler.path=/usr/bin/ \
  --build-property runtime.tools.ctags.path=/usr/bin \
  --build-property build.f_cpu=16500000L \
  --output-dir out .
```
