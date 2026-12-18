# SeqH7 – sekwencer MIDI w stylu QY700 (STM32H7S78-DK)

Nazwa robocza, łatwo ją zmienić.

## Struktura repo

```
SeqH7/
  core/          rdzeń sekwencera, czyste C99, bez HAL (testowany na PC)
    inc/         seq_config.h, seq_model.h, seq_engine.h, midi_out.h, seq_port.h, demo_pattern.h
    src/         seq_model.c, seq_engine.c, midi_out.c, demo_pattern.c (demo utworu)
  app/           aplikacja (przycisk, LED-y, ekran) – też bez HAL, korzysta z board.h
  port_stm32/    STM32: TIM2 = zegar tików, UART7 = MIDI OUT, board.h na LED-ach i USER
  test/          host_test.c – testy rdzenia na PC (gcc)
  sim/           symulator płytki na Windows: ten sam core/ + app/, okno zamiast HAL
  instruments/   definicje urządzeń w formacie Cakewalk/SONAR (.ins)
  tools/         ins_dump – podgląd, co SeqH7 rozumie z pliku .ins
  fw/            <- tu utworzysz projekt STM32CubeIDE (Boot + Appli)
  backup/        lokalne kopie robocze (poza gitem, w .gitignore)
```

## Etap 1 rdzenia: model danych i sekcje (zgodnie ze specyfikacją v0.2)

- **480 PPQN**, tempo 25–300 BPM, porty **OUT-A** i **OUT-B** (FR-025).
- **Model** (`seq_model.h`): partia = slot instrumentu (port, kanał, mute), klip = materiał MIDI,
  sekcja = jeden pattern na partię + długość w taktach + opcjonalny fill-in, utwór = partie + sekcje + metrum.
  Kanał zapisany w zdarzeniu klipu jest pomijany, gra kanał partii (propozycja P-03 ze specyfikacji).
  `seq_song_validate()` sprawdza limity: 32 partie, 1–64 takty, fill bez własnego fill-inu itd.
- **Pattern Mode** (`seq_engine.c`): patterny zapętlają się według długości sekcji (FR-016),
  żądanie sekcji w trakcie grania ustawia sekcję oczekującą, ostatnie żądanie wygrywa (FR-018),
  przełączenie na najbliższym takcie albo na końcu sekcji (FR-024), fill-in gra raz przed sekcją
  docelową, a żądanie w trakcie fill-inu zmienia jego cel (FR-023). Wybranie tej samej sekcji gra jej fill-in.
- Stop w trakcie fill-inu: kolejny start gra sekcję docelową, bez fill-inu.
- Jeszcze nie ma: SysEx w klipach, Program Change z INIT, Chord Track, Song Mode, Pattern Chain, wejście MIDI.
  Program Change nie jest w patternach demo: brzmienia na Ketronie ustaw ręcznie (kanał 1 bas, 2 lead, 10 perkusja).

## Kamień milowy 1: pattern grany na MIDI DIN

Po starcie płytka sama gra demo: sekcję A (bas kanał 1, lead kanał 2 w polimetrze 3/4 na 4/4,
perkusja kanał 10, 120 BPM) i wysyła MIDI Clock / Start na MIDI OUT (Arduino D1 = PE8 = UART7_TX).
OUT-B nie ma jeszcze UART-u; dane dla niego są odrzucane.

### 1. Projekt w STM32CubeIDE

1. File → New → STM32 Project → zakładka **Board Selector** → `STM32H7S78-DK`.
2. Nazwa: `SeqH7`. Odznacz *Use default location* i ustaw `D:\MyGit\SeqH7\fw`.
3. Jeśli kreator zapyta o inicjalizację peryferiów płytki – **Yes** (konfiguruje
   zewnętrzne pamięci, z których startuje aplikacja).
4. Seria H7RS tworzy projekt z podprojektami **Boot** (wewnętrzny flash) i **Appli**
   (zewnętrzny flash XSPI). Cały nasz kod idzie do **Appli**.

### 2. Konfiguracja w CubeMX (.ioc)

**UART7** (piny PE7 = D0/RX, PE8 = D1/TX), przypisany do kontekstu *Appli*:
- Mode: Asynchronous
- Baud rate: **31250**, 8 bitów, brak parzystości, 1 bit stopu
- NVIC: **UART7 global interrupt – Enabled**, priorytet np. **5**

**TIM2** (32-bitowy), przypisany do kontekstu *Appli*:
- Clock Source: Internal Clock
- Prescaler: tak, żeby licznik szedł z **1 MHz** → `Prescaler = (zegar timera w MHz) − 1`.
  Zegar timera odczytasz w zakładce *Clock Configuration* (APB1 Timer clocks),
  np. przy 300 MHz → `299`.
- Counter Period: `1041` (i tak zostanie nadpisany w kodzie; 480 PPQN przy 120 BPM ≈ 1042 µs na tik)
- **auto-reload preload: Disable** (ważne!)
- NVIC: **TIM2 global interrupt – Enabled**, priorytet **taki sam jak UART7** (5)

Zapisz .ioc → Generate Code.

> Sprawdź zworki i mostki lutownicze: wg UM3289 UART7 może być kierowany
> na STMod+ (SB1/SB5/SB7) – D0/D1 muszą być połączone z PE7/PE8.
> Najprościej zmierzyć ciągłość PE8 ↔ pin D1 na złączu Arduino.

### 3. Podpięcie kodu do projektu Appli

W projekcie **Appli**: *Properties → C/C++ General → Paths and Symbols*:
- **Source Location → Link Folder…** → zaznacz *Link to folder in the file system* →
  `D:\MyGit\SeqH7\core\src`, potem tak samo `D:\MyGit\SeqH7\app` i `D:\MyGit\SeqH7\port_stm32`
- **Includes (GNU C) → Add…** → `D:\MyGit\SeqH7\core\inc`, `D:\MyGit\SeqH7\app` oraz `D:\MyGit\SeqH7\port_stm32`
  (zaznacz *Add to all configurations*)

W `Appli/Core/Src/main.c`, tylko w sekcjach USER CODE:

```c
/* USER CODE BEGIN Includes */
#include "seq_app.h"
/* USER CODE END Includes */

/* USER CODE BEGIN 2 */
seq_app_init();
/* USER CODE END 2 */

/* USER CODE BEGIN 3 */   // wewnątrz while(1)
seq_app_poll();
/* USER CODE END 3 */
```

Jeśli przy linkowaniu pojawi się błąd *multiple definition of
`HAL_TIM_PeriodElapsedCallback`* (CubeMX generuje go, gdy podstawą czasu HAL jest
timer), dodaj symbol `SEQ_APP_OWNS_TIM_CB=0` (*Paths and Symbols → Symbols*)
i w callbacku w main.c, w sekcji USER CODE, wywołaj `seq_app_tim_elapsed(htim);`.

### 4. Test

- MIDI shield na Arduino, kabel MIDI OUT → wejście syntezatora / interfejsu.
- Build Boot i Appli, flash (Boot do wewnętrznego, Appli do XSPI przez External Loader).
- Oczekiwane: bas na kanale 1, linia na kanale 2, syntezator synchronizuje się do 120 BPM.
- Bez syntezatora: oscyloskop na PE8 – ramki 32 µs/bit, MIDI Clock co ~20,8 ms (24 na ćwierćnutę).

## Testy rdzenia na PC

```
cd test
gcc -std=c99 -Wall -Wextra -I../core/inc ../core/src/seq_engine.c ../core/src/seq_model.c \
    ../core/src/midi_out.c ../core/src/demo_pattern.c host_test.c -o host_test
./host_test
gcc -std=c99 -Wall -Wextra -I../core/inc ../core/src/ins.c ins_test.c -o ins_test
./ins_test
```

Sprawdza: brak wiszących nut, liczbę MIDI Clock, Start/Stop, brak dryfu tempa
(1000 ćwierćnut przy 133,37 BPM z dokładnością do 1 µs), walidację utworu, zapętlanie patternów
w sekcji (FR-016), moment przełączenia na takcie i na końcu sekcji (FR-024), fill-iny (FR-023),
regułę „ostatnie żądanie wygrywa” (FR-018), mute, kanał partii i port OUT-B, metrum 3/4 i 6/8.

## Symulator płytki na Windows (`sim/`)

Szybki test bez wgrywania: okno udaje STM32H7S78-DK – ekran 800×480, LED-y LD1–LD4,
przycisk USER i MIDI OUT na dowolny port Windowsa (GS Wavetable, loopMIDI → DAW /
wavestate native, interfejs USB) albo „brak” z samym monitorem MIDI.

```
core/  + app/      <- wspólne, te same pliki na płytce i w symulatorze
port_stm32/        <- HAL: TIM2, UART7, GPIO (płytka)
sim/main.c         <- Windows: wątek zamiast TIM2, port MIDI zamiast UART7, okno zamiast GPIO/LCD
```

**Budowanie** (Visual Studio z „Desktop development with C++”):
- dwuklik `sim\build_sim.bat` → `build\sim\Release\seqsim.exe` (plus testy rdzenia), albo
- Visual Studio → *File → Open → Folder…* → `D:\MyGit\SeqH7\sim` (CMake), cel `seqsim.exe`, F5 –
  z debuggerem, breakpointy w `app.c` / `seq_engine.c` działają jak na PC.

**Obsługa:** SPACJA (przytrzymaj) = USER → start/stop, `+`/`-` tempo ±1 BPM, `[`/`]` ±0,1 BPM,
`1`–`9` mute partii, `F1`–`F4` sekcja A, B, FILL A, FILL B, `T` przełączanie na takcie / na końcu sekcji,
`K` metronom wł./wył., `L` wyjście metronomu: MIDI + urządzenie / MIDI / urządzenie
(MIDI: kanał 10 na OUT-A, wood block, akcent nuta 76, pozostałe miary 77; urządzenie: karta dźwiękowa PC,
na płytce kodek i gniazdo słuchawkowe – jeszcze nieuruchomione, opóźnienie w symulatorze ok. 46 ms),
`M` czyści monitor, menu *MIDI OUT* wybiera port (OUT-A i OUT-B idą na ten sam port Windowsa).
Ekran: u góry bloki sekcji (bieżąca jasna, fill fioletowy, oczekująca miga na żółto), pasek postępu sekcji,
pod spodem takt bieżącego patternu każdej partii.
LED-y: LD1 gra, LD2 każda ćwierćnuta, LD3 zgubione bajty MIDI, LD4 każdy takt (szybko miga, gdy sekcja czeka).
„spóźnienie tiku max” to jitter Windowsa (setki µs są normalne; na płytce < 1 µs).

**Definicje instrumentów (.ins):** symulator wczytuje wszystkie pliki z `instruments\`.
W menu *Definicja* wybierasz definicję dla portu (i osobno dla kanału 10). Monitor pokazuje
wtedy nazwy brzmień (PC), instrumentów perkusji i kontrolerów, a panel – co jest ustawione
na każdym grającym kanale. Czytnik (`core/src/ins.c`) działa bez malloc i strumieniowo,
linia po linii, więc na płytce pójdzie z karty SD do PSRAM. Testy: `ctest` (cel `ins_test`).

Zasada: wszystko, co nie dotyka sprzętu, piszemy w `core/` lub `app/` i najpierw
sprawdzamy w symulatorze. Na płytkę idzie dopiero to, co gra na PC.

## Następne kroki

1. Etap 2 rdzenia: Chord Track i transpozycja sekcji (FR-032), INIT (FR-005–FR-011), SysEx w klipach.
2. FreeRTOS: zadania UI / pliki / USB, sekwencer zostaje w przerwaniu timera.
3. Model danych utworu + odczyt/zapis SMF z microSD.
4. LVGL na ekranie 800×480.
5. USB: host na CN18 (HS), device MIDI na CN17 (FS).
