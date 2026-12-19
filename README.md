# SeqH7 – sekwencer MIDI w stylu QY700 (STM32H7S78-DK)

Nazwa robocza, łatwo ją zmienić.

## Struktura repo

```
SeqH7/
  core/          rdzeń sekwencera, czyste C99, bez HAL (testowany na PC)
    inc/         seq_config.h, seq_model.h, seq_engine.h, midi_out.h, seq_port.h, demo_pattern.h
    src/         seq_model.c, seq_engine.c, midi_out.c, demo_pattern.c (demo utworu),
                 ctl_map.c (klawiatura USB i nanoKONTROL2 → komendy sekwencera)
  app/           aplikacja (przycisk, LED-y, ekran) – też bez HAL, korzysta z board.h
  port_stm32/    STM32: TIM2 = zegar tików, UART7 = MIDI OUT (open-drain), board.h na LED-ach i USER,
                 lcd_h7s78.c = LTDC 800x480 RGB565, dwa bufory w PSRAM 0x90000000/0x90200000,
                 usb_host.c = host USB na CN18 (TinyUSB: hub, MIDI, klawiatura HID), tusb_config.h,
                 audio_h7s78.c = klik metronomu na kodeku WM8904 (I2S6, gniazdo słuchawkowe),
                 i2c1.c = wspólna magistrala I2C1 (TCPP03, WM8904), wm8904/ = sterownik ST
  lib/tinyusb/   TinyUSB 0.21.0 (tylko src/ z portem DWC2), nie edytować
  test/          host_test.c – testy rdzenia na PC (gcc)
  sim/           symulator płytki na Windows: ten sam core/ + app/, okno zamiast HAL
  instruments/   definicje urządzeń w formacie Cakewalk/SONAR (.ins)
  tools/         ins_dump – podgląd, co SeqH7 rozumie z pliku .ins
  fw/            projekt STM32CubeMX/CubeIDE: SeqH7.ioc, Boot, Appli, ExtMemLoader (z szablonu ST Template_XIP)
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

### 1. Projekt `fw/` (gotowy w repo)

`fw/SeqH7.ioc` powstał z szablonu ST **Template_XIP** (pakiet STM32CubeH7RS 1.3.0) z dodanymi:
- **UART7** (kontekst Appli): PE7 = RX = Arduino D0, PE8 = TX = Arduino D1, 31250 bodów 8N1, przerwanie włączone;
- **TIM2** (kontekst Appli): zegar 300 MHz, Prescaler 299 (licznik 1 MHz), Counter Period 1041,
  auto-reload preload wyłączony, przerwanie włączone.

UART7 i TIM2 mają ten sam priorytet NVIC (0), czego wymaga `midi_out` (patrz `midi_out.h`).
Podprojekty: **Boot** (wewnętrzna flash, uruchamia Appli z pamięci XSPI), **Appli** (nasz kod, XIP z zewnętrznej
flash), **ExtMemLoader** (loader zewnętrznej flash dla CubeProgrammera/CubeIDE).

Od CubeIDE 2.0 konfigurator jest osobnym programem: zmiany peryferiów rób w **STM32CubeMX**
(otwórz `fw/SeqH7.ioc` → *Generate Code*), kod piszesz w CubeIDE. CubeMX zachowuje sekcje USER CODE.
Kod SeqH7 jest podpięty do projektu Appli jako foldery linkowane `SeqH7/core`, `SeqH7/app`, `SeqH7/port_stm32`
(plus ścieżki include), a w `fw/Appli/Src/main.c` w sekcjach USER CODE są wywołania
`seq_app_init()` i `seq_app_poll()`.

### 2. Import do STM32CubeIDE

1. *File → Import… → General → Existing Projects into Workspace*.
2. *Select root directory*: `D:\MyGit\SeqH7\fw\STM32CubeIDE`. Zaznacz **SeqH7_Boot**, **SeqH7_Appli**,
   **SeqH7_ExtMemLoader**. Nie zaznaczaj *Copy projects into workspace*.

### 3. Budowanie i wgrywanie

1. Zbuduj **SeqH7_ExtMemLoader**. Skrypt `postbuild.sh` kopiuje `SeqH7_ExtMemLoader.stldr` do folderu
   ExternalLoader CubeProgrammera (zmienna `STM32_PRG_PATH`, ustawiana przez instalator CubeProgrammera).
2. Zbuduj **SeqH7_Boot** i **SeqH7_Appli**.
3. *Debug* → konfiguracja **SeqH7_Appli Debug**: wgrywa Boot do wewnętrznej flash, potem Appli przez loader
   do zewnętrznej flash, i startuje.

### 4. Test

- MIDI shield na Arduino, kabel MIDI OUT → wejście syntezatora / interfejsu.
- Build Boot i Appli, flash (Boot do wewnętrznego, Appli do XSPI przez External Loader).
- Oczekiwane: bas na kanale 1, linia na kanale 2, syntezator synchronizuje się do 120 BPM.
- Bez syntezatora: oscyloskop na PE8 (Arduino D1) – ramki 32 µs/bit, MIDI Clock co ~20,8 ms (24 na ćwierćnutę).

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
Ekran (ten sam na płytce): na dole 16 pól aktywności MIDI kanałów OUT-A (błysk przy każdym komunikacie,
jasność wg velocity, kanał 10 pomarańczowy, kreska pod polem = kanał używany); u góry bloki sekcji (bieżąca jasna, fill fioletowy, oczekująca miga na żółto), pasek postępu sekcji,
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

## USB: klawiatura i kontroler MIDI (CN18)

Złącze **CN18 (USB1, HS)** pracuje jako host: hub USB → klawiatura HID + Korg nanoKONTROL2
(USB-MIDI). Płytka sama daje 5 V na CN18 (układ TCPP03 przez I2C1, bez stosu USB-PD),
więc hub nie musi mieć zasilacza, o ile urządzenia biorą razem < ~1 A.
Do huba z wtykiem USB-A potrzebna przejściówka USB-C (wtyk) → USB-A (gniazdo), typu OTG.
CN17 (FS) jest tylko urządzeniem – nie do klawiatury.

Lewy górny róg ekranu, cztery kwadraty: czerwony = zasilanie VBUS, biały = jest urządzenie,
zielony = kontroler MIDI, niebieski = klawiatura. Biała ramka mignie, gdy przyszła komenda.

| Klawiatura | Funkcja | nanoKONTROL2 |
|---|---|---|
| Spacja | start / stop | PLAY (start), STOP |
| Esc | stop | |
| F1–F12 | sekcja 1–12 | S1–S8 = sekcja 1–8, R1–R8 = 9–16 |
| ← / → | poprzednia / następna sekcja | ◀◀ / ▶▶, TRACK ◀ / ▶ |
| ↑ ↓ = − (Shift ×10) | tempo ±1 BPM | pokrętło 1: 60–187 BPM |
| 1–9, 0 | mute ścieżki 1–10 | M1–M8 |
| T | zmiana sekcji: takt / koniec | SET |
| K / L | metronom wł./wył. / wyjścia | CYCLE / REC |

Pierwszy nanoKONTROL (ze scenami) ma inną mapę – wybierana automatycznie po PID USB
(0x0117 = nanoKONTROL2, inny PID Korga = pierwszy model), dla fabrycznej sceny 1:
PLAY start, STOP stop, REW/FF poprzednia/następna sekcja, LOOP metronom, REC wyjścia metronomu,
górne przyciski 1–9 = sekcje, dolne 1–9 = mute, pokrętło 1 = tempo.

Obie mapy zakładają fabryczną scenę (CC na dowolnym kanale, przyciski w trybie momentary). Strzałki, Esc i F9–F12 działają też w symulatorze, przez tę samą mapę.

## Metronom z płytki (gniazdo słuchawkowe)

Wyjście „urządzenie” metronomu (FR-034) gra na kodeku WM8904 płytki – gniazdo słuchawkowe.
I2S6 (MCK PA3, CK PA5, WS PA4, SDO PB5), zegar z PLL3Q 50 MHz → MCLK 12,5 MHz, fs ≈ 48,8 kHz,
bez DMA (przerwanie SPI6 dopełnia FIFO). Dźwięk jak w symulatorze: gasnący sinus
1760 Hz (akcent) / 1100 Hz. Włączanie: K na klawiaturze albo LOOP na nanoKONTROL,
wybór wyjść: L / REC (MIDI + urządzenie → MIDI → urządzenie).

## Następne kroki

1. Etap 2 rdzenia: Chord Track i transpozycja sekcji (FR-032), INIT (FR-005–FR-011), SysEx w klipach.
2. FreeRTOS: zadania UI / pliki / USB, sekwencer zostaje w przerwaniu timera.
3. Model danych utworu + odczyt/zapis SMF z microSD.
4. LVGL na ekranie 800×480.
5. USB: device MIDI na CN17 (FS); mapa kontrolera MIDI do edycji (learn).
