# SeqH7 – sekwencer MIDI w stylu QY700 (STM32H7S78-DK)

Nazwa robocza, łatwo ją zmienić.

Instrukcja użytkownika: [po polsku](docs/instrukcja.pl.md) · [in English](docs/manual.en.md)

## Stan: beta

Od wersji 1.0.0-beta.1 dochodzą tylko poprawki błędów, a nowe funkcje czekają na wersję po 1.0.

Przed 1.0 trzeba:

1. Sprawdzić na płytce długie granie (godzina i więcej), odłączanie urządzeń USB i zapis na kartę w trakcie, z nowym Boot (niżej).
2. Zdecydować o kompensacji I/O interfejsów XSPI: errata ES0596 (Rev 11, „I/O compensation could alter duty-cycle”) zaleca przy szybkim
   DTR wyłączyć automatyczną, a `fw/Boot/Src/stm32h7rsxx_hal_msp.c` jej używa, jak szablon ST.

**PSRAM (Boot).** Układ APS256XXN odświeża się sam, ale tylko gdy CE# jest wysoki, a niski może być najwyżej 4 µs (tCEM w karcie układu,
1 µs w wersji na rozszerzony zakres temperatur). `Refresh = 196` w `fw/Boot/Src/main.c` i `fw/SeqH7.ioc` zwalnia go po 2 µs przy 100 MHz,
jak w BSP od ST; szablon ST miał 0, czyli bez limitu. Zmiana jest w **SeqH7_Boot**, więc trzeba wgrać też Boot, nie tylko Appli.

Nie ma i nie będzie w 1.0: wyjścia OUT-B (ukryte, patrz „OUT-B”), SysEx (także z importu), EXPRESSION i dowolnych CC, zmian metrum w utworze, eksportu do pliku MIDI,
MIDI learn dla pokręteł, kopiowania samych wybranych nut.

## Struktura repo

```
SeqH7/
  core/          rdzeń sekwencera, czyste C99, bez HAL (testowany na PC)
    inc/         seq_config.h, seq_model.h, seq_engine.h, midi_out.h, seq_port.h, demo_pattern.h,
                 song_edit.h (zmiany w utworze z cofaniem, także podczas grania),
                 seq_record.h (nagrywanie nut do patternu), midi_in.h (bajty MIDI IN → komunikaty), clip_job.h (działania na taktach)
    src/         seq_model.c, seq_engine.c, midi_out.c, midi_route.c (instrumenty logiczne), demo_pattern.c (demo utworu),
                 project.c (format pliku projektu .sq7), smf.c (plik MIDI → utwór), sty.c (styl Yamahy → utwór), harmony.c (akordy i reguły zmiany nut), ctl_map.c (klawiatura USB i nanoKONTROL2 → komendy sekwencera)
  app/           aplikacja – też bez HAL, korzysta z board.h
                 app.c = sterowanie, komunikaty, LED-y; ui.c = ekran; sections.c = ekran SECTIONS; parts.c = ekrany PARTS i INIT; pattern.c = ekran PATTERN i nagrywanie; sounds.c = listy brzmień; ins_data.c = listy wbudowane (z tools/ins2c.ps1); touch.c = palce na ekranie; projects.c = projekty na karcie (pliki przez storage.h); import.c = pliki MIDI i style z karty i ekran IMPORT; gfx.c = prostokąty i tekst;
                 devices.c = ekran DEVICES: wyjścia i instrumenty logiczne; inputs.c = ekran INPUTS: klawiatury i źródła akordów; metronome.c = ekran METRONOME; harms.c = ekran HARMONY: reguły partii; chords.c = ekran CHORDS: akordy utworu i ich nagrywanie; typing.c = wpisywanie nazw; splash.c = ekran startowy (splash_data.c z tools/splash2c.c); version.h = numer wersji; usb_in.c / usb_out.c = pakiety USB-MIDI;
                 ui_font_data.c = czcionki 8×16, 12×24, 16×32, 24×48 (z tools/fontgen, licencja: FONT-LICENSE.txt)
  port_stm32/    STM32: TIM2 = zegar tików, UART7 = MIDI OUT (open-drain) i MIDI IN, board.h na LED-ach i USER,
                 lcd_h7s78.c = LTDC 800x480 RGB565, dwa bufory w PSRAM 0x90000000/0x90200000,
                 usb_host.c = host USB na CN18 (TinyUSB: hub, MIDI, klawiatura HID), tusb_config.h,
                 audio_h7s78.c = klik metronomu na kodeku WM8904 (I2S6, gniazdo słuchawkowe),
                 i2c1.c = wspólna magistrala I2C1 (TCPP03, WM8904, GT911), wm8904/ = sterownik ST,
                 touch_gt911.c = panel dotykowy (odczyt co 10 ms z pętli głównej, do 5 palców)
                 sd_h7s78.c = karta microSD (SDMMC1, 4 bity, DMA), storage_sd.c = pliki na niej (FatFs)
  lib/tinyusb/   TinyUSB 0.21.0 (tylko src/ z portem DWC2); własne zmiany w sterowniku DWC2 opisuje VERSION.txt
  lib/fatfs/     FatFs R0.15 z pakietu STM32CubeH7RS 1.3.0, nasz jest tylko ffconf.h
  lib/stm32_sd/  sterownik HAL SD z tego samego pakietu (dlaczego tutaj: VERSION.txt)
  test/          host_test.c – testy rdzenia na PC, ui_test.c – testy ekranu i sterowania bez okna
  sim/           symulator płytki na Windows: ten sam core/ + app/, okno zamiast HAL
  instruments/   definicje urządzeń w formacie Cakewalk/SONAR (.ins)
  tools/         ins_dump – podgląd, co SeqH7 rozumie z pliku .ins; fontgen – generator czcionek; ins2c.ps1 – wbudowuje listy z instruments/ w program; splash2c.c – pakuje grafikę startową
  Othernfo/ux-claude/  projekt UX: opis ekranów (SeqH7-UX.md) i makiety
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
- Żądanie można anulować; anulowane w trakcie fill-inu wraca do poprzedniej sekcji. Fill na żądanie gra fill
  bieżącej sekcji i do niej wraca (według trybu zmiany BAR / END).
- Mute działa od razu: brzmiące nuty dostają note off. CC i Program Change wyciszonej partii nadal idą.
- Stop w trakcie fill-inu: kolejny start gra sekcję docelową, bez fill-inu.
- Ten rozdział opisuje sam początek rdzenia. Chain, akordy i wejście MIDI doszły później, patrz niżej; czego nadal nie ma, mówi rozdział „Stan: beta”.
  Patterny demo nie mają ustawionych brzmień: wybierz je na ekranie INIT (kanał 1 bas, 2 lead, 10 perkusja).

## Kamień milowy 1: pattern grany na MIDI DIN

Bez projektu na karcie wczytuje się demo i czeka na PLAY. Gra sekcję A (bas kanał 1, lead kanał 2 w polimetrze 3/4 na 4/4,
perkusja kanał 10, 120 BPM) i wysyła MIDI Clock / Start na MIDI OUT (Arduino D1 = PE8 = UART7_TX).
**OUT-B** nie ma UART-u, a dane dla niego są odrzucane, więc nie ma go na listach wyjść. Pokazuje się tylko w projekcie, którego partia
albo instrument go używa: jako niepodłączone, dopóki nie wybierzesz innego wyjścia. Gdy płytka dostanie UART, wystarczy `HAS_OUT_B 1` w `app/devices.c`.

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
Kod SeqH7 jest podpięty do projektu Appli jako foldery linkowane `SeqH7/core`, `SeqH7/app`, `SeqH7/port_stm32`,
`SeqH7/tinyusb`, `SeqH7/fatfs`, `SeqH7/stm32_sd` (plus ścieżki include i symbol `HAL_SD_MODULE_ENABLED`), a w `fw/Appli/Src/main.c` w sekcjach USER CODE są wywołania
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
    ../core/src/midi_out.c ../core/src/midi_route.c ../core/src/demo_pattern.c ../core/src/ctl_map.c \
    ../core/src/project.c ../core/src/harmony.c ../core/src/song_edit.c ../core/src/seq_record.c ../core/src/midi_in.c ../core/src/clip_job.c host_test.c -o host_test
./host_test
gcc -std=c99 -Wall -Wextra -I../core/inc ../core/src/ins.c ins_test.c -o ins_test
./ins_test
gcc -std=c99 -Wall -Wextra -I../core/inc ../core/src/smf.c ../core/src/seq_engine.c ../core/src/seq_model.c \
    ../core/src/midi_out.c ../core/src/midi_route.c ../core/src/project.c ../core/src/harmony.c smf_test.c -o smf_test -lm
./smf_test            # ./smf_test plik.mid… odtwarza też te pliki i porównuje czas każdej nuty
gcc -std=c99 -Wall -Wextra -I../core/inc ../core/src/sty.c ../core/src/smf.c ../core/src/seq_engine.c ../core/src/seq_model.c \
    ../core/src/midi_out.c ../core/src/midi_route.c ../core/src/project.c ../core/src/harmony.c sty_test.c -o sty_test
./sty_test            # ./sty_test plik.sty… opisuje też te style i gra je pod wieloma akordami
```

Sprawdza: brak wiszących nut, liczbę MIDI Clock, Start/Stop, brak dryfu tempa
(1000 ćwierćnut przy 133,37 BPM z dokładnością do 1 µs), walidację utworu, zapętlanie patternów
w sekcji (FR-016), moment przełączenia na takcie i na końcu sekcji (FR-024), fill-iny (FR-023),
regułę „ostatnie żądanie wygrywa” (FR-018), anulowanie, fill na żądanie, czas do zmiany sekcji, mute,
kanał partii i port OUT-B, metrum 3/4 i 6/8, mapy klawiatury i obu nanoKONTROL,
cofanie 12 800 losowych zmian utworu i 3000 takich zmian podczas grania (bez wiszących nut).

`ui_test` (budowany razem z symulatorem) uruchamia `app/` na sztucznej płytce z dwoma buforami ramki: sprawdza
komunikaty oraz to, że ekran odświeżany tylko w zmienionych miejscach jest identyczny z narysowanym od nowa.
Sprawdza też zapis projektu przerwany na każdym kroku i uszkodzone pliki (sztuczna karta w pamięci).
`usb_driver_test` uruchamia sterownik hosta USB (TinyUSB z naszymi zmianami) na modelu kontrolera i huba: urządzenie, które milczy,
nie przyjmuje danych, nie odpowiada albo odpowiada STALL, nie może zająć procesora i musi potem ruszyć dalej.
`ui_test --bmp FOLDER` zapisuje sprawdzone ekrany jako BMP.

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

**Obsługa:** klawisze są te same co na płytce (tabela niżej); Backspace czyści monitor, przycisk USER naciska się myszą.
Mysz na ekranie LCD działa jak jeden palec (kilka palców naraz sprawdza tylko `ui_test`).
Menu *MIDI OUT* wybiera port (OUT-A i OUT-B idą na ten sam port Windowsa). nanoKONTROL podłączony do PC jest
wykrywany po nazwie i działa jak na płytce. Menu *MIDI IN* wybiera klawiaturę, z której nagrywa się nuty. Opóźnienie kliku z karty dźwiękowej PC to ok. 46 ms.

Opcje: `--port N` (-1 = bez MIDI), `--in NAZWA` (inne wejście MIDI niż nanoKONTROL), `--keys NAZWA` (klawiatura do nagrywania), `--nk1` / `--nk2` (pokaż kontroler
jako podłączony), `--mock N` (utwór testowy jak na makietach, N sekcji),
`--usb NAZWA` (port wyjściowy Windowsa udaje syntezator podłączony po USB; można podać kilka razy),
`--card FOLDER` (folder udający kartę SD, domyślnie `sdcard` obok programu), `--no-card` (puste gniazdo).
Zmiana nazwy tego folderu w czasie pracy działa jak wyjęcie karty.

LED-y: LD1 gra, LD2 każda miara, LD3 świeci w czasie nagrywania, a miga 2 s po zgubieniu bajtów MIDI albo błędzie karty, LD4 każdy takt (szybko miga, gdy sekcja
czeka; świeci stale w czasie fill-inu).
„spóźnienie tiku max” to jitter Windowsa (setki µs są normalne; na płytce < 1 µs).

**Definicje instrumentów (.ins):** symulator wczytuje wszystkie pliki z `instruments\`.
W menu *Definicja* wybierasz definicję dla portu (i osobno dla kanału 10). Monitor pokazuje
wtedy nazwy brzmień (PC), instrumentów perkusji i kontrolerów, a panel – co jest ustawione
na każdym grającym kanale. Czytnik (`core/src/ins.c`) działa bez malloc i strumieniowo,
linia po linii, więc na płytce pójdzie z karty SD do PSRAM. Testy: `ctest` (cel `ins_test`).

Zasada: wszystko, co nie dotyka sprzętu, piszemy w `core/` lub `app/` i najpierw
sprawdzamy w symulatorze. Na płytkę idzie dopiero to, co gra na PC.

## USB: klawiatura i kontroler MIDI (CN18)

Złącze **CN18 (USB1, HS)** pracuje jako host: hub USB → klawiatura HID, Korg nanoKONTROL2, klawiatury i syntezatory
USB-MIDI (do 8 naraz, do nich też wysyła, patrz „Ekran DEVICES”). Płytka sama daje 5 V na CN18 (układ TCPP03 przez I2C1) i na liniach CC zgłasza się jako host, czego wymagają stacje USB-C; stosu USB-PD nie ma.
Gdy zworka JP1 stoi na STLK (domyślnie), płytka razem z hubem i urządzeniami bierze prąd z portu PC: do 500 mA. Kilka syntezatorów
zasilanych z USB to za dużo: użyj huba z własnym zasilaczem. Zasilanie samej płytki z CN18 wymaga JP1 na 7-8 i innego programu.
Stacja USB-C z własnym zasilaczem ma w środku kilka hubów (razem może ich być 6). Urządzenie, które nie odpowiada, dostaje trzy próby,
potem na dole ekranu jest „USB: a device does not answer”, a kolej mają następne; po ponownym wpięciu próby zaczynają się od nowa.
Do huba z wtykiem USB-A potrzebna przejściówka USB-C (wtyk) → USB-A (gniazdo), typu OTG.
CN17 (FS) jest tylko urządzeniem – nie do klawiatury.

Litery w prawym górnym rogu ekranu: K = klawiatura, N = nanoKONTROL (wypełnione = podłączone), I = MIDI IN (jest klawiatura USB-MIDI albo przyszła już jakaś nuta)
(jeszcze nie ma), S = karta SD (czerwone = karty nie da się odczytać). Odłączenie urządzenia niczego nie zatrzymuje.

**Opóźnienie klawiatury USB:** TinyUSB pracuje w przerwaniu PendSV (najniższy priorytet, niżej niż zegar sekwencera), więc
klawisz gra i zapisuje się od razu (urządzenie MIDI, które milczy, jest pytane co 1 ms), także gdy pętla główna rysuje ekran. Nauczone pady, przyciski i klawiatura HID czekają
w kolejce na pętlę główną (`app/usb_in.c`).

### Ekran PLAY

Napisy na ekranie są po angielsku. Górna belka: start/stop, pozycja, tempo, utwór, tryb zmiany (SWITCH: BAR = na
takcie, END = na końcu sekcji), metronom (CLICK), urządzenia. Pod nią: co gra, co nastąpi i za ile (miary, powyżej 8
miar takty) i FILL; dalej 16 sekcji i 16 partii, każde w dwóch rzędach po 8: nazwa, aktywność MIDI, pasek pętli (tyle pól, ile taktów
ma pattern). Kolory: zielony = gra, bursztynowy = czeka, fioletowy = fill, błękitny = wybór i bank kontrolera.
Klawisze F1–F8, 1–8 i kontroler działają na rząd z błękitnym polem po prawej (SECTIONS 1–8, partie 1–8). Dotknięcie drugiego pola
przełącza je na drugi rząd, a dotknięcie błękitnego pokazuje następne 16: sekcje od 17 albo partie 17–32.
Każda akcja daje komunikat na 2 s. Fill nie ma numeru w rzędzie sekcji; litera F oznacza sekcję, która ma fill.
UNDO i MENU działają na każdym ekranie; miejsca z napisem „Coming soon” przyjdą w następnych etapach.

### Prawa ręka: R1–R4 (PLAY)

Klawiatura może grać naraz na czterech partiach, jak głosy prawej ręki w aranżerach. Dół ekranu PLAY to cztery
miejsca R1–R4: biały przycisk = gra, szary = wyłączone, „+ part” = puste. Obok są cztery zestawy One Touch.

- **Dotknięcie** włącza i wyłącza miejsce od razu, także podczas grania. Puste miejsce otwiera listę partii.
- **Przytrzymanie** pozwala wybrać inną partię. RIGHT HAND obok (albo MENU → Right hand) otwiera ekran ustawień.
- Na ekranie ustawień są cztery karty i pola: HAND, PLAYS, PART, OCTAVE (−3…+3), LOW KEY i HIGH KEY. Zakres klawiszy pozwala
  podzielić klawiaturę, np. bas do B3, fortepian od C4. Drugie dotknięcie karty włącza ją lub wyłącza, CLEAR opróżnia.
- **Zakres z klawiatury MIDI**: gdy wybrane jest pole LOW KEY albo HIGH KEY, jego ramka miga, a naciśnięty klawisz staje się
  granicą i nie gra. Można próbować wiele razy. Wybór innego pola albo wyjście z ekranu przywraca granie. Gdy granice się
  miną, druga przesuwa się na ten sam klawisz. Bez klawiatury: przeciągnięcie pola albo lista po przytrzymaniu.
- Przełączać można też klawiszami Shift+1–4 i padami: funkcje RIGHT 1–4 na ekranie MAPPING.
- **One Touch (OTS 1–4)** pamięta całą prawą rękę: partie R1–R4, które z nich grają, oktawy i zakresy klawiszy. Głośność i brzmienie
  należą do partii, więc zestaw ich nie zmienia.
  - Dotknięcie przywołuje zestaw od razu, także podczas grania. Biały = gra ten zestaw, biała ramka = coś w nim potem zmieniono.
  - Przytrzymanie pustego zapisuje w nim R1–R4. Przytrzymanie zajętego otwiera listę: przywołaj albo „Store in…”. Zapis przy pustych
    R1–R4 czyści zestaw („Clear…”). To samo jest w polu ONE TOUCH na ekranie prawej ręki.
  - **OTS LINK** (pole obok) = sekcja przywołuje swój zestaw, gdy zaczyna grać: Main A → OTS 1, Main B → OTS 2 itd. Sekcje bez litery
    A–D liczą się po kolei. Intro, ending, fill i pusty zestaw niczego nie zmieniają.
  - Też klawisze Shift+5–8 i pady (OTS 1–4 na ekranie MAPPING). Zestawy zapisują się w projekcie.
- Klawisz trzymany podczas zmiany kończy się tam, gdzie się zaczął. Zmiana działa od następnego klawisza. Puszczony pedał,
  pitch bend, modulacja i aftertouch wracają do zera także na partii, która już nie gra.
- Zanim wybierze się pierwsze miejsce, klawiatura gra na wybranej partii, jak dotąd. Gdy miejsca są, ale wszystkie wyłączone, milczy.
- Na PATTERN, PARTS i INIT słychać tylko partię, którą się tam edytuje, a podczas nagrywania tylko partię nagrywaną.
- Głośność każdej partii jest na ekranie MIXER. Ustawienia zapisuje SAVE razem z projektem; UNDO ich nie cofa, ale partia
  usunięta i przywrócona przez UNDO wraca na swoje miejsce. Projekt zapisany tą wersją otwiera się też w starszej, bez R1–R4.

### Ekran SECTIONS

Tabela utworu: wiersz = sekcja (4 na stronie, 5 bez paska CHAIN, fille na końcu listy), kolumna = partia (8 z banku), pole = pattern.
W polu jest długość patternu i pasek z długością sekcji podzieloną na powtórzenia; **≠** znaczy, że pattern nie mieści
się w sekcji całą liczbę razy. „+” to puste miejsce, partie z mute są przygaszone. Zielona nazwa = gra,
bursztynowa = czeka, fioletowa = fill, błękitne = wybrane.

Wszystko można zmieniać także podczas grania; zmiana wchodzi od razu, bez przerwy w nutach i zegarze. Nie da się tylko
usunąć sekcji, która gra albo czeka. Zmiany zapisuje dopiero SAVE.

- **Wybór i otwieranie:** pierwsze dotknięcie wybiera, drugie otwiera. Puste pole dostaje pattern 4 takty bez nut,
  nazwa sekcji otwiera warstwę z wszystkimi 32 partiami tej sekcji i przyciskami START, DUPLICATE, CLEAR, DELETE.
- **Pola u góry** dotyczą wybranej sekcji: LENGTH 1–64 takty, FILL, POSITION (kolejność, a więc też klawisz F),
  TYPE (section / intro / ending / fill). Zmienia się je przeciąganiem palca (8 px = 1 takt, listy 3 razy wolniej), klawiszami
  `[` `]` (które pole) i `+` `−`, albo pokrętłami 1–8 (listy: 4 kroki = 1 pozycja).
  Przytrzymanie **TYPE** albo **FILL** otwiera listę wartości: section / intro / ending / fill albo none, wszystkie fille i „+ New fill”
  (nowy, pusty fill od razu przypisany do sekcji). Obecna wartość ma dopisek „now”, niedostępna jest przygaszona
  i po wybraniu mówi, dlaczego.
- **Intro** (TYPE = intro, znak →) gra raz i przechodzi do następnej sekcji bez jej filla. Pole FILL ma wtedy nazwę **NEXT**: „by the name”
  łączy sekcje o tej samej ostatniej literze (Intro A → Main A), a gdy takiej nie ma, bierze następną zwykłą sekcję; z listy można
  wybrać inną. PLAY pokazuje, co przyjdzie i za ile. Sekcja wybrana podczas intro czeka do jego końca, też bez filla.
- **Ending** (TYPE = ending, znak END) gra raz i zatrzymuje sekwencer. Następny PLAY zaczyna od sekcji, która grała przed nim. Sekcja
  wybrana podczas endingu wchodzi jak zwykle i nic się nie zatrzymuje.
- Podczas nagrywania patternu intro i ending się powtarzają, a w chain o kolejności, powtórzeniach i końcu decydują kroki chain.
- **MENU** (też przytrzymanie pola): nowa sekcja, nowy fill, duplikat, start, czyszczenie, usuwanie, kopiowanie
  i wklejanie patternu, Redo, PANIC.
- **Pasek CHAIN** pod tabelą to 8 kroków tej samej kolejności co w SONG. „+” dopisuje na końcu sekcję wybraną w tabeli,
  a wybór zostaje w tabeli, więc utwór układa się na zmianę: sekcja, „+”, sekcja, „+”. Dotknięcie kroku wybiera go,
  a pola u góry są wtedy polami kroku (SECTION, REPEAT, POSITION, AT END); drugie dotknięcie przechodzi do niego,
  przytrzymanie otwiera menu kroku. Dotknięcie tabeli wraca do pól sekcji. Pole CHAIN po prawej (albo przesunięcie
  palcem po pasku) pokazuje następne 8 kroków, przytrzymane otwiera SONG. Grający krok jest zielony, a pasek idzie za nim.
  Z klawiatury: strzałka w dół z ostatniego wiersza wchodzi na pasek, w górę wraca. „Hide chain in SECTIONS” w menu
  kroku chowa pasek i oddaje piąty wiersz; przywraca go „Show chain in SECTIONS” w MENU ekranu SONG (po włączeniu
  płytki pasek jest zawsze widoczny).
- **UNDO** cofa 32 ostatnie zmiany utworu i pisze, co cofnęło; przytrzymane ponawia. Szybka seria zmian tej samej
  wartości (przerwy poniżej 1 s) to jeden krok. Otwarcie projektu czyści historię; tempo, mute i pliki jej nie mają.
- NAME: dotknięcie otwiera wpisywanie nazwy sekcji (jak dla partii, niżej), przytrzymanie listę gotowych nazw. UNDO przywraca starą.
- HARMONY: czy sekcja idzie za granym akordem. „off” gra jak nagrana, „on” według reguł partii, „root only” tylko przesuwa się
  z podstawą akordu (dla wstępów i zakończeń z własnymi akordami). Lista ma też „on / off in all sections”.
- CHORD: akord, nad którym nagrane są patterny sekcji (na początku CMaj7). Przeciąganie zmienia podstawę, przytrzymanie otwiera
  listę typów; „as played” bierze akord z klawiatury. Bez dobrego CHORD harmonia trafia w złe nuty.
- Wpisywanie liczb: „Coming soon”.

### Ekran PATTERN i nagrywanie

Pokazuje nuty jednego patternu: partia i sekcja są w prawym górnym polu. Na ekran wchodzi się zakładką PATTERN albo
z SECTIONS: drugie dotknięcie pola z patternem (Enter). Z PLAY otwiera się sekcja, która właśnie gra.

**Skąd biorą się nuty:** klawiatura USB-MIDI w hubie na CN18 (z urządzeń Korga tylko nuty, pitch bend i aftertouch, bo CC
sterują ekranem), gniazdo MIDI IN shielda (Arduino D0) albo klawisze po lewej stronie ekranu. Na PATTERN słychać je na wybranej partii, także bez nagrywania;
na PARTS i INIT jest to partia wybrana tam, a na pozostałych ekranach partie prawej ręki R1–R4 (jeśli są wybrane). Kanał, na którym nadaje klawiatura, nie ma znaczenia.

**Nagrywanie:**

1. Wybierz sekcję i partię. Przyciski R 1–8 na nanoKONTROL2 wybierają partię z każdego ekranu.
2. REC (klawisz R, przycisk REC na nanoKONTROL): czerwona ramka miga, nagrywanie jest gotowe.
3. PLAY: odliczanie, potem sekcja gra od początku, a nuty wpadają do patternu. Pattern gra w pętli, więc w następnym
   przejściu słychać już nagrane nuty i można dograć kolejne. Nowe nuty pojawiają się na ekranie co miarę.
4. REC kończy nagrywanie, a muzyka gra dalej; STOP kończy jedno i drugie. UNDO cofa całe nagranie naraz.

W czasie grania REC zaczyna od razu. Jeśli gra inna sekcja, REC przełącza na sekcję z ekranu w najbliższym miejscu zmiany (SWITCH) i nagrywa od jej początku.
Zmiana partii w trakcie zapisuje nagranie i nagrywa dalej w nowej. Na pustym polu REC tworzy nowy pattern.

**Nowy pattern i nowa partia:** gdy partia nie ma patternu w tej sekcji, na środku jest przycisk „+ NEW PATTERN”.
Za ostatnią partią (prawe górne pole, PgDn) jest miejsce na nową: „+ NEW PART” tworzy partię razem z pustym patternem.
To samo robią REC, pierwsza nuta i MENU → New pattern, New part.

Wybrana partia jest jedna na wszystkich ekranach: na PLAY ma niebieski pasek z nazwą i ramkę. To ją słychać z klawiatury, dopóki nie wybrano partii prawej ręki.

Pola widoku RECORD:

| Pole | Znaczenie |
| --- | --- |
| MODE | Overdub: nuty dochodzą do starych. Replace: stare nuty milkną i znikają w pierwszym przejściu, tylko tam, gdzie muzyka już przeszła. Step: nagrywanie krokowe (patrz niżej) |
| COUNT-IN | 0, 1 albo 2 takty odliczania; metronom gra wtedy zawsze |
| IN QUANT. | kwantyzacja nagrywanych nut: off, 1/4, 1/8, 1/8T, 1/16, 1/16T, 1/32; długości nut się nie zmieniają |
| LENGTH | długość patternu, 1–64 takty; przy pustym polu długość nowego. Skrócenie ucina nuty, kręcenie z powrotem je oddaje |
| PUNCH IN, PUNCH OUT | takty, które REC nagrywa, np. od 2 do 3 (patrz niżej); PUNCH IN off = cały pattern |
| VELOCITY | as played albo stała dynamika 1–127 |
| CLICK | metronom: rec only (tylko w czasie nagrywania), always, off |

- Nagrywane są też kontrolery, pitch bend i aftertouch. Bank i Program Change nie: brzmienie wybiera się w INIT.
- Nuta zagrana do 1/16 przed pierwszym taktem trafia na jego początek.
- Dotyk w obu widokach: przesunięcie po nutach w pionie = wysokość, w poziomie = strona; prawe górne pole = następna
  partia, przytrzymane = poprzednia.
- Klawisze w RECORD: ← → strona, ↑ ↓ wysokość, PgUp i PgDn partia, `[` `]` pole, `+` `−` wartość, Enter lista,
  Delete czyści pattern.
- MODE, COUNT-IN, IN QUANT., PUNCH, VELOCITY i „rec only” nie są zapisywane w projekcie.

**Punch od taktu do taktu:** PUNCH IN wybiera pierwszy takt, PUNCH OUT ostatni (bez PUNCH IN jest nieaktywne). Zakres
widać jako czerwony pasek pod linijką taktów. REC nagrywa wtedy tylko w tych taktach: nuty zagrane wcześniej i później
słychać, ale nie trafiają do patternu. W trybie Replace stare nuty milkną i znikają tylko w zakresie; reszta gra jak
zwykle. Nuta zagrana do 1/16 przed PUNCH IN trafia na jego początek, nuta trzymana za PUNCH OUT kończy się na nim, a IN
QUANT. nie przesuwa nut poza zakres. Pattern gra w pętli, więc w każdym przejściu można dogrywać w tych taktach.
Zakres zmienia się przed nagraniem, nie w trakcie. Takty liczą się od początku patternu; gdy pattern jest krótszy,
zakres kończy się na jego końcu.

**Nagrywanie krokowe** (MODE: Step): REC zapala czerwony przycisk STEP i nie potrzebuje grania, działa też przy
zatrzymanym utworze. Każdy klawisz klawiatury MIDI albo klawisz na ekranie wstawia nutę w miejscu kursora, z długością
LENGTH z ROLL i dynamiką klawisza (albo stałą VELOCITY z RECORD). Klawisze trzymane razem to akord w jednym miejscu.
Gdy wszystkie są puszczone, kursor idzie o jedno pole GRID; za końcem patternu wraca na początek. Pauza to przesunięcie
kursora: w ROLL strzałka → albo dotknięcie pola. UNDO cofa ostatnią nutę albo cały akord naraz, a nagrywanie trwa dalej.
COUNT-IN, IN QUANT. i PUNCH nie są w tym trybie używane. Wybrana nuta nie brzmi przy przesuwaniu kursora, bo STEP
wziąłby ją za klawisz. REC kończy nagrywanie krokowe; na pustym polu pierwsza nuta tworzy pattern.

**Poprawianie nut** (widok ROLL, także w czasie grania, ale nie w czasie nagrywania): niebieska ramka to kursor, jedno
pole siatki GRID.

- Pierwsze dotknięcie stawia kursor albo wybiera nutę, drugie w tym samym miejscu wstawia nutę albo ją usuwa. Na pustym
  polu pierwsza nuta tworzy pattern.
- Pasek VELOC.: dotknięcie ustawia dynamikę najbliższej nuty, przeciągnięcie rysuje dynamikę wszystkich mijanych.
  Nuty akordu zmieniają się razem; jedną z nich zmienia pole VELOCITY.
- Wybrana nuta jest niebieska i zmieniają ją pola. Gdy pod kursorem nie ma nuty, NOTE i POSITION przesuwają kursor,
  a LENGTH i VELOCITY ustawiają następną nutę.

| Pole | Znaczenie |
| --- | --- |
| NOTE, POSITION | wysokość i miejsce (takt.miara.tik); POSITION przesuwa o pole siatki |
| LENGTH, VELOCITY | długość nuty (kropka = o połowę dłuższa, „173 t” = długość w tikach, nagrana) i dynamika 1–127 |
| GRID | siatka kursora: 1/4, 1/8, 1/8T, 1/16, 1/16T, 1/32 |
| BAR, VIEW | strona i liczba taktów na ekranie; w czasie grania strona idzie za muzyką; do wstawiania palcem najwygodniejszy jest VIEW 1 bar |

Klawisze w ROLL: ← → pole siatki (Shift: takt), ↑ ↓ półton (Shift: oktawa), Home i End początek i koniec, Enter wstawia
albo usuwa, Insert wstawia, Delete usuwa nutę, `[` `]` i `+` `−` pola. Cały pattern czyści MENU → Clear pattern.
Przy zatrzymanym utworze wybrana i wstawiona nuta brzmi. Kolejne obroty jednego pola i jedno pociągnięcie po VELOC. to jeden krok UNDO.

**Kilka nut naraz** (widok ROLL): przytrzymaj palec na nutach (0,6 s) i przeciągnij: biała ramka wybiera nuty, które
choć trochę w niej leżą. Przytrzymanie bez ruchu dodaje nutę pod palcem do wybranych albo ją z nich zdejmuje, a na
pustym miejscu zdejmuje wszystkie. Wybrane nuty są niebieskie, także ich słupki w VELOC. Zwykłe dotknięcie kończy
wybór i tylko przesuwa kursor. Klawiatura: Ctrl+A wybiera wszystkie nuty patternu; MENU ma „Select all notes”,
„Select none” i „Delete chosen notes”.

- Pola pokazują pierwszą wybraną nutę, a zmieniają wszystkie: NOTE i POSITION przesuwają je o tyle samo (o półtony i
  o pola GRID), VELOCITY dodaje do każdej tyle samo (w granicach 1–127), LENGTH daje wszystkim tę samą długość.
- Gdy któraś nuta wyszłaby poza klawisze albo poza pattern, zmiana się nie dzieje i jest komunikat.
- Wybrane nuty mijają inne bez szkody: kolejne obroty jednego pola liczą się od stanu sprzed pierwszego obrotu i są
  jednym krokiem UNDO. Nuta postawiona w miejscu innej o tej samej wysokości zastępuje ją, a nutę, która jeszcze
  brzmi, skraca.
- Delete (albo MENU) usuwa wybrane. Wybór trwa po zmianach i po UNDO, dopóki te nuty są w patternie; inny pattern
  zaczyna bez wyboru. Naraz można wybrać do 1024 nut. Kopiowania samych wybranych nut jeszcze nie ma.

**Kroki** (widok STEPS): 16 dużych pól to kolejne pola siatki GRID dla jednego głosu, pod nimi 10 głosów naraz. Partie
na kanale 10 otwierają się w STEPS, pozostałe w ROLL; widok można zmienić. Przy triolach i w 3/4 pól jest 12.

- Dotknięcie pola wstawia uderzenie albo je usuwa, przeciągnięcie zmienia jego dynamikę, przytrzymanie robi akcent
  (dynamika z pola ACCENT), a drugie przytrzymanie go zdejmuje.
- Dotknięcie nazwy głosu wybiera go i gra; w czasie nagrywania też nagrywa. Małe pole: pierwsze dotknięcie wybiera
  głos i krok, drugie zmienia krok. Przesunięcie w pionie = następne głosy, w poziomie = strona.
- Lista zawiera 10 głosów General MIDI i wszystkie inne użyte w patternie. Innego używa się przez pole NOTE.
- Pola: DRUM (głos), NOTE (jego nuta), VELOCITY (uderzenie pod kursorem albo następne), ACCENT, GRID, BAR.
- Klawisze: ← → krok (Shift: takt), ↑ ↓ głos, reszta jak w ROLL.
- Suwaki 1–8 nanoKONTROL ustawiają dynamikę ośmiu kroków wiersza z kursorem, a w ROLL ośmiu pól siatki od kursora.
  Działają tylko tam, gdzie jest nuta. Suwak działa od razu, więc pierwszy ruch może zmienić wartość skokowo.

**Kwantyzacja i swing przy odtwarzaniu** (pola QUANTIZE w ROLL i STEPS, SWING w STEPS): ustawienie partii,
zapisywane w projekcie. Nuty w patternie zostają takie, jak nagrane; przesuwa je dopiero silnik w czasie grania.
Na stałe zapisuje je job QUANTIZE.

- QUANTIZE: off, 1/4, 1/8, 1/8T, 1/16, 1/16T, 1/32. Nuta gra w najbliższym punkcie siatki; nuta tuż przed końcem
  patternu gra na początku następnego przebiegu. Kontrolery zostają na swoich miejscach.
- SWING: off, 51–75%. Co druga nuta siatki QUANTIZE (bez QUANTIZE: 1/16) gra później; 66% to triola.
- Kręcenie jednym pokrętłem przez sekundę to jeden krok UNDO.

**Działania na taktach** (widok JOB): wybierz kafel, ustaw pola, naciśnij EXECUTE (Enter). Jedno EXECUTE to jeden krok
UNDO. Działa też w czasie grania, ale nie w czasie nagrywania.

| Kafel | Co robi | Pola |
| --- | --- | --- |
| QUANTIZE | przesuwa nuty do siatki na stałe | VALUE siatka, STRENGTH 0–100% drogi |
| HUMANIZE | losowe odchyłki, za każdym razem inne | TIMING ± tiki, VELOCITY ± |
| TRANSPOSE | półtony −48…+48; nuty, które wyszłyby poza zakres, zostają | VALUE |
| VELOCITY | dynamika × SCALE + VALUE | VALUE, SCALE |
| GATE TIME | długość nut: LENGTH albo obecna, × SCALE | LENGTH, SCALE |
| COPY | kopiuje takty w miejsce TARGET i zastępuje to, co tam jest; pattern może urosnąć | TIMES, TARGET |
| INSERT | wstawia tyle samo pustych taktów przed FROM, pattern rośnie | |
| DELETE | wycina takty, pattern się skraca | |
| SHIFT | przesuwa wszystko; co wychodzi za zakres, wraca z drugiej strony | STEPS, UNIT |
| CLEAR | opróżnia takty, długość zostaje | WHAT: wszystko, nuty, kontrolery |
| CRESCENDO | dynamika × START na początku zakresu, × END na końcu; akcenty zostają | START, END |
| EXTRACT | przenosi albo kopiuje nuty do patternu innej partii, np. werbel na osobną ścieżkę | MODE, TARGET |

- FROM i TO to takty patternu. PARTS: all działa na wszystkie patterny sekcji (TRANSPOSE omija wtedy kanał 10).
- DRUMS (przy innych partiach NOTES) ogranicza działanie do jednej nuty; kontrolery zostają wtedy nietknięte.
- Pattern dłuższy od sekcji gra tylko do jej końca: po COPY i INSERT sprawdź długość sekcji w SECTIONS.
- Klawisze: strzałki wybierają kafel, `[ ]` i `+ −` pola, Enter wykonuje.
- Po EXECUTE przycisk mruga przez 0,4 s: DONE (zmieniono) albo NOT DONE (nic nie zmieniono, powód w komunikacie).

**Lista zdarzeń** (widok LIST): wszystkie zdarzenia patternu z dokładnymi wartościami, jedno w wierszu (11 na ekranie):
nuty, CC, program, pitch bend, pressure i poly aftertouch. Zawsze jedno zdarzenie jest wybrane (niebieski wiersz) i zawsze
jest widoczne; jego aktywne pole jest białe. Zielony znak przy wierszu pokazuje, co właśnie zagrało.

- Edycja: dotknij komórki wiersza (POSITION, TYPE, VALUE, VELOC., LENGTH). To wybiera zdarzenie i jego pole, które
  zmieniają potem przyciski − i + obok listy, pokrętło albo przeciągnięcie pola u góry. Enter otwiera listę wartości.
- Przyciski obok listy: ▲ PAGE i ▼ PAGE przesuwają wybór o stronę (przytrzymanie: pierwsze / ostatnie zdarzenie),
  − i + zmieniają aktywne pole wybranego zdarzenia o jeden krok.
- Palec przesuwany po liście w górę lub w dół przesuwa wiersze razem z wyborem (wiersz ekranu = wiersz listy).
- Pola: TYPE, POSITION, NOTE / CONTROL / PROGRAM / BEND, VELOCITY / VALUE, LENGTH (tylko nuty), QUANTIZE, FILTER, STEP.
  Nazwy pól 3 i 4 zależą od rodzaju zdarzenia; pole, którego zdarzenie nie ma, jest wygaszone.
- TYPE zmienia rodzaj zdarzenia, a wartości, które znaczą to samo, zostają (nuta E2 120 → CC 40 = 120).
  Powrót do nuty przywraca jej dynamikę i długość. Na pustej liście TYPE mówi, co zrobi INSERT.
- POSITION i LENGTH zmieniają się o STEP: 1 tick, 10 ticks, 1/32, 1/16T, 1/16 (domyślnie), 1/8, 1/4 albo takt.
  LENGTH pokazuje tiki (480 na ćwierćnutę).
- FILTER pokazuje tylko jeden rodzaj: notes, no notes, CC, program, P.bend, pressure (z poly AT).
- INSERT wstawia kopię wybranego zdarzenia o STEP później, DELETE je usuwa. Na dotyk: przytrzymaj wiersz,
  w MENU są „Insert event” i „Delete event”. Program change i CC w tym samym miejscu co nuty stoją przed nimi.
- Klawisze: ↑ ↓ zdarzenie (Shift: strona), ← → pierwsze zdarzenie poprzedniego / następnego taktu, Home / End,
  Insert, Delete; `[ ]` i `+ −` pola, Enter lista wartości.
- Kursor jest wspólny z ROLL i STEPS: nuta wybrana w LIST jest pod kursorem w ROLL i odwrotnie.
- Kręcenie jednym pokrętłem (albo − i +) przez sekundę to jeden krok UNDO; po UNDO wybrane jest najbliższe zdarzenie.
- Suwaki w LIST nic nie robią. Nie ma jeszcze SysEx (silnik go jeszcze nie przechowuje) ani nazw programów.

### Ekran PARTS

Partia = jeden instrument utworu: wyjście, kanał MIDI i własne ustawienia, wspólne dla wszystkich sekcji. Po lewej 8 partii
banku (w sumie do 32), z paskiem aktywności; po prawej: w których sekcjach wybrana partia ma pattern i kto jeszcze gra
na tym samym wyjściu i kanale. Wszystko można zmieniać podczas grania, trwające nuty kończą się na starym kanale.

- **Wybór:** dotknięcie partii albo strzałki. „+ NEW” w pierwszym wolnym miejscu (też Insert) dodaje partię na kanale,
  którego nikt nie używa. **DELETE PART** (Delete) usuwa partię razem z jej patternami we wszystkich sekcjach; UNDO je przywraca.
- **Pola u góry** dotyczą wybranej partii i zmieniają się tak samo jak na SECTIONS (przeciąganie, `[` `]` i `+` `−`,
  pokrętła 1–8). Przytrzymanie pola albo Enter otwiera listę; na liście kanałów widać w nawiasie, kto kanał zajmuje.
  - NAME: dotknięcie otwiera wpisywanie nazwy (niżej), przytrzymanie listę gotowych nazw. Też MENU → Rename part.
  - OUTPUT: instrument z ekranu DEVICES – wyjście OUT-A, urządzenie USB albo instrument złożony ze stref.
    Czerwony = nie jest teraz podłączony. CHANNEL 1–16 liczy się dla stref z kanałem „of part”.
  - VOLUME 0–127 i PAN L64–R63 to CC 7 i CC 10. „—” = SeqH7 nic nie wysyła i instrument zostaje przy swoim;
    pierwszy ruch ustawia 100 albo środek, a wraca się do „—” z listy („not sent”).
    Wartości idą do instrumentu od razu po zmianie, po otwarciu projektu i po **SEND INIT**.
  - TRANSP. −48…+48 półtonów; nuty spoza zakresu MIDI nie grają. Przesuwa wszystkie nuty partii, więc przy perkusji zostaw 0.
  - MUTE: dotknięcie włącza i wyłącza (jak na PLAY, UNDO go nie dotyczy).
- INPUT: „Coming soon”.

**Wpisywanie nazwy:** litery na ekranie, enkoderem (obrót wybiera, naciśnięcie wpisuje) albo z klawiatury USB. Podświetlona
stara nazwa znika przy pierwszej literze. OK / Enter zatwierdza, CANCEL / BACK / Esc zostawia starą.

### Ekran MIXER (PARTS → MIXER, z PLAY od razu: MIXER w prawym dolnym rogu)

Osiem partii banku obok siebie. Bank zmienia pole PARTS w rogu, przesunięcie palcem w bok albo przycisk banku kontrolera.

- **Suwak** to VOLUME (CC 7). Przeciągaj kolumnę w górę lub w dół z dowolnego miejsca: wartość rusza od obecnej, bez skoku.
  Można kilkoma palcami naraz. Pusty suwak i „—” = głośność nie jest wysyłana; pierwszy ruch zaczyna od 100.
  Pasek obok suwaka to aktywność MIDI partii.
- **Suwaki i górny rząd pokazują to, co gra teraz**: gdy pattern (CC 7, 10, 91, 93), zmiana INIT w SONG albo klawiatura ustawi partii
  inną wartość, widać ją od razu. Sama partia się nie zmienia (jej wartości są na PARTS i INIT), a ruch suwaka albo pokrętła zaczyna od tego, co widać.
  Partie na tym samym wyjściu i kanale mają wspólne wartości.
- **LOCK**: głośność partii zmienia tylko suwak (i pole VOLUME). CC 7 z patternów, zmiany INIT i klawiatury jest pomijane na całym kanale partii;
  PAN, REVERB i CHORUS idą dalej. Włączony zostawia głośność, jaka jest w tej chwili. Zapisuje się w projekcie, UNDO go cofa; jest też w MENU.
- **Górny rząd** to parametr pokręteł: PAN, REVERB albo CHORUS. Zmienia go przycisk pod HARMONY. Pole przeciąga się,
  a przytrzymanie otwiera listę (także „not sent”).
- **INIT** pod suwakiem otwiera ekran INIT tej partii: brzmienie, głośność, efekty. BACK wraca do MIXER.
- **MUTE** działa od razu, jak na PLAY.
- **SOLO**: przycisk MUTE pod PAN przełącza osiem klawiszy MUTE na SOLO (i z powrotem). Słychać wtedy tylko partie zaznaczone, może być ich kilka,
  także te z MUTE; gdy żadna nie jest zaznaczona, gra to, co zwykle. Na ekranie MIXER przełącza też klawisze M kontrolera. Powrót na MUTE wyłącza wszystkie SOLO,
  a wcześniejsze MUTE zostają. Na innych ekranach uciszone partie mają napis „NO SOLO”. SOLO działa na patterny, nie na prawą rękę, i nie zapisuje się
  w projekcie. Wyłącza je też „Unmute all parts”.
- **RESET** ustawia wybranej partii VOLUME 100, PAN środek, REVERB 40 i CHORUS 20,
  ale tylko tam, gdzie coś jest wysyłane. UNDO cofa RESET i cały ruch suwaka jednym krokiem.
- **Suwaki 1–8 kontrolera** to głośność, **pokrętła 1–8** górny rząd. Suwak trzeba „złapać”: głośność rusza dopiero,
  gdy suwak minie jej obecną wartość. Błękitny trójkąt pokazuje, gdzie stoi prawdziwy suwak, a pasek na dole podpowiada kierunek.
- Suwaki działają jako głośność także na pozostałych ekranach poza PATTERN, a na PLAY pokrętła to pan.
- Klawiatura: ← → partia, ↑ ↓ głośność (Shift ×10), `[` `]` parametr, `+` `−` zmiana, Enter lista, I ekran INIT partii, Delete RESET.
  Enkoder: dotknij kolumny lub pola i kręć, albo wybierz je enkoderem i naciśnij.
- Nie ma jeszcze EXPRESSION ani dowolnego CC.

### Ekran HARMONY (PARTS → HARMONY)

Tu ustala się, jak każda partia idzie za akordem. Najkrótsza droga dla własnego utworu:

1. **USUAL RULES** daje reguły partiom, które jej nie mają: „bass” w nazwie = bass, „lead”, „solo”, „melod”, „phrase” = melody,
   perkusja (kanał 10, „drum”, „perc”, „kit”) zostaje bez reguły, reszta = chord.
2. **FOLLOW** włącza harmonię we wszystkich sekcjach (albo w jednej, gdy wybrana jest w polu SECTION).
3. W SECTIONS ustaw CHORD, czyli akord, nad którym nagrane są patterny.

Wiersz to partia: reguła, jej odstępstwa od zwykłych ustawień i po prawej, czyja to reguła. Dotknięcie wybiera partię, drugie
(albo przytrzymanie) otwiera listę reguł. Pola dotyczą wybranej partii:

- **SECTION**: „all” = reguła partii dla całego utworu. Wybrana sekcja = reguła tylko dla niej („only here”);
  „as the part” z listy RULE albo Delete ją usuwa. „other in 2” znaczy, że dwie sekcje mają własną.
- **RULE**:

| Reguła | Co robi z nutami |
|---|---|
| off | gra jak nagrane (perkusja) |
| root | przesuwa wszystko o podstawę akordu |
| melody | przesuwa i dopasowuje każdy stopień do skali akordu |
| chord | bierze najbliższe nuty akordu, ręka prawie się nie rusza |
| bass | jak melody, a podstawa staje się basem z C/E |
| mel.minor, harm.minor, nat.minor, dorian | przesuwa; akord molowy obniża tercję, tercję i sekstę, tercję, sekstę i septymę albo tercję i septymę |
| arpeggio | przesuwa, a nuty akordu zamienia na nuty nowego |

- **HIGH ROOT**: najwyższa podstawa, do której partia idzie w górę; wyższe idą w dół (F# = nie wyżej niż F#).
- **LOW NOTE, HIGH NOTE**: zakres, w którym zostają nuty, przenoszone o oktawy. Gdy pole miga, ustawia je klawisz klawiatury MIDI.
- **HELD NOTE**: nuta trwająca w chwili zmiany akordu: „again” gra od nowa w nowym akordzie, „stop” kończy się, „stays” trwa dalej.
- **SOURCE**: własny akord źródłowy partii; „section” = CHORD sekcji.
- **CHORDS**: gra nad wszystkimi akordami, tylko durowymi albo tylko molowymi. „some” to inny wybór z importowanego stylu.

Zmiany słychać od następnej nuty, także podczas grania, i cofa je UNDO. Klawisze: ↑ ↓ partia, ← → pole, + − zmiana, Enter lista.
Import stylu Yamahy ustawia to wszystko sam.

### Ekran INIT (PARTS → INIT)

Tu wybiera się instrument partii. **LIST** to lista brzmień: GM, GS (Roland SC-88), XG (Yamaha) albo SD1000 (Ketron).
Po lewej są grupy (rodziny brzmień, w SD1000 banki A–D, na końcu zestawy perkusyjne), po prawej brzmienia grupy;
„More…” albo przesunięcie palcem w pionie zmienia stronę. Liczby przy nazwie to numer programu i bank.
Niebieski pasek pod grupą pokazuje, gdzie jest obecne brzmienie partii.

- **Dotknięcie brzmienia** wybiera je i od razu wysyła do instrumentu, także podczas grania: bank (CC 0, CC 32) i Program Change.
  UNDO przywraca i wysyła poprzednie.
- Pola u góry: SOUND (przeciąganie albo `+` `−` = następne i poprzednie brzmienie), VOLUME, PAN,
  REVERB (CC 91), CHORUS (CC 93), CHANNEL, TRANSP. „—” = nic nie jest wysyłane.
- **PART** w prawym górnym rogu: dotknięcie = następna partia, przytrzymanie = poprzednia (klawisze PgUp, PgDn).
- **SEND** wysyła wszystko jeszcze raz, np. po włączeniu instrumentu. **NO SOUND** (Delete): SeqH7 nie wysyła brzmienia.
- Klawisze: strzałki = brzmienia, Home i End = poprzednia i następna grupa, `[` `]` = pole, `+` `−` = wartość.
- INIT wszystkich partii idzie też po otwarciu projektu. Brzmienie zapisuje się w projekcie razem z nazwą.
- Zestawy perkusyjne GM, GS i SD1000 grają tylko na kanale 10 (program o tym przypomina); w XG na każdym.
- **Własne listy:** skopiuj pliki `.ins` (Cakewalk / SONAR) na kartę do folderu `/seqh7`. Są czytane
  przy starcie i po włożeniu karty („Card ready: 3 lists of sounds”) i pojawiają się w LIST za wbudowanymi. Zostają
  w pamięci po wyjęciu karty.
  - Jeden plik może mieć wiele instrumentów; do 64 plików po najwyżej 4 MB, w ANSI albo UTF-8.
  - Instrument o tej samej nazwie co wbudowany (np. „GS”) zastępuje go. „X Drums” to zestawy perkusyjne listy „X”.
  - Grupy to banki z pliku; przy małych bankach rodziny GM albo zakresy programów 1-8, 9-16… Program z oznaczeniem
    `Drum[…]=1` trafia do „Drum kits”.
  - Jeśli pliku zabraknie, partia nadal wysyła zapisane brzmienie, tylko lista jest niedostępna.
- Listy wbudowane powstają z plików `instruments/*.ins`. Po zmianie pliku uruchom `tools/ins2c.ps1` i skompiluj program.

### Ekran SONG / CHAIN

CHAIN to kolejność utworu: kroki, a w każdym sekcja grana 1–99 razy. Na ekranie mieści się 40 kafelków (5 rzędów
po 8), a w sumie można mieć 128 kroków. Kafelek pokazuje numer kroku, sekcję, liczbę powtórzeń (`x2`) i takt, od
którego krok się zaczyna. Za ostatnim krokiem jest wolne miejsce „+”.

- **Wybór:** pierwsze dotknięcie albo strzałki wybierają krok (cyjan). Drugie dotknięcie: przy zatrzymanym PLAY
  zacznie od tego kroku, a w trakcie grania ten krok przyjdzie w następnym momencie zmiany (SWITCH).
- **PLAY / STOP w lewym górnym rogu** gra na ekranach SONG chain od wybranego kroku (napis SONG), a na pozostałych ekranach sekcje (napis PLAY). To samo
  robią spacja, przycisk USER i Start kontrolera. Chain rusza też z paska CHAIN pod tabelą SECTIONS, gdy wybrany jest na nim krok. Podczas grania ten przycisk zatrzymuje;
  na inny krok przechodzi się drugim dotknięciem kroku, jak zwykłym
  żądaniem sekcji. Grający krok jest zielony i pokazuje, które to powtórzenie (`1/2`).
- **Zmiany podczas grania:** chain trzyma się grającego kroku, także gdy wstawisz, usuniesz lub przesuniesz kroki przed nim
  albo użyjesz UNDO. Usunięty grający krok kończy bieżące powtórzenie, a po nim gra ten, który był następny. Nowa sekcja
  grającego kroku wchodzi od następnego powtórzenia.
- Żądanie sekcji albo fill-in z PLAY, klawiszy lub kontrolera przejmuje granie i kończy chain; STOP i PLAY na ekranie SONG zaczynają go znowu od wybranego kroku.
- **ADD** wstawia za wybranym krokiem sekcję wybraną na SECTIONS. Insert wstawia kopię wybranego kroku przed nim,
  a Delete usuwa krok. Przytrzymanie kafelka otwiera menu: kopia, usunięcie, przesunięcie wcześniej lub później, ADD.
- **Pola u góry:**
  - SECTION: z listy (przytrzymanie, Enter) albo pokrętłem; fill-in nie może być krokiem.
  - REPEAT: 1–99 razy.
  - POSITION: takt początku kroku, tylko do odczytu.
  - AT END: po ostatnim kroku Stop albo Loop (od pierwszego kroku).
  - TEMPO: tempo na początku kroku, gdy ustala je zmiana z CONTROL; zmienia się je tam.
  - FILL, TRANSP. i INIT: „Coming soon”.
- Chain zapisuje się w pliku projektu (blok `CHAN`); starsze pliki otwierają się z pustym. Każda zmiana idzie do UNDO.
  Usunięcie sekcji usuwa jej kroki, a sekcji grającej w chain nie da się zmienić w fill-in.

### Ekran SONG / TRACKS

Przycisk TRACKS w SONG pokazuje, co gra każda partia w każdym takcie chain. To podgląd: nic tu się nie zapisuje.

- Osiem wierszy to partie z banku, kolumny to takty (16, 32 lub 64 na stronie). U góry każdy krok chain ma numer pierwszego
  taktu i nazwę sekcji. Pole taktu znaczy, że partia ma tam pattern, a jasne kreski pokazują ćwierci taktu, w których zaczynają
  się nuty. Wyciszona partia jest przygaszona. Grający takt jest zielony, a strona idzie za nim.
- **Wybór:** dotknięcie taktu wybiera partię i takt (cyan), drugie otwiera jego pattern w PATTERN. Klawisze: strzałki, Enter,
  Home, End, PgUp, PgDn. CHAIN ma potem wybrany ten sam krok, a PLAY gra od początku tego kroku.
- **Zakres taktów:** przytrzymaj takt i przesuń palec, użyj Shift + strzałek albo pól FROM i TO.
- **JOB** otwiera PATTERN / JOB z tym zakresem. Takty utworu są przeliczane na takty patternu, więc zakres musi leżeć w jednym
  kroku; gdy pattern jest krótszy od zakresu albo zakres przechodzi do następnego powtórzenia, JOB dostaje cały pattern.
  Zmiana działa wszędzie, gdzie ten pattern gra.
- **Pola u góry:** PART, BAR, FROM, TO, MUTE i VIEW można zmieniać. STEP i PATTERN tylko pokazują krok i długość patternu.

### Ekran SONG / CONTROL

Przycisk CONTROL w SONG pokazuje ścieżki sterujące nad taktami chain. Zmienia się w nich **TEMPO** i **INIT** (brzmienie i poziomy
partii); METER, SECTIONS i CHORDS są do podglądu (akordy zmienia się w widoku CHORDS). Ścieżkę wybiera dotknięcie jej wiersza albo pole TRACK.

**Ścieżka TEMPO**

- **Zmiana tempa** obowiązuje od swojego miejsca (takt i miara) do następnej zmiany. Przed pierwszą zmianą chain gra w tempie projektu,
  także gdy AT END = Loop wraca na początek. W utworze może być 128 zmian; kreska pokazuje miejsce, a wysokość szarego pola tempo.
- **Wybór:** dotknięcie taktu; gdy jest w nim zmiana, wybiera się ta najbliższa palca. Drugie dotknięcie albo **ADD** wstawia tu
  zmianę z tempem, które w tym miejscu obowiązuje. Gdy zmiana już jest, przycisk ma napis **DELETE**. Przytrzymanie otwiera menu.
- **Pola u góry:** BAR i BEAT przesuwają kursor, CHANGE przechodzi od zmiany do zmiany, TEMPO zmienia o 1 BPM, FINE o 0,01 BPM,
  VIEW to 16, 32 lub 64 takty. Zmiana TEMPO albo FINE w miejscu bez zmiany wstawia nową.
- **Klawisze:** strzałki w bok = takt, z Shift = miara, w górę i w dół = poprzednia i następna zmiana, Enter lub Insert = ADD, Delete,
  `+` `−` = 1 BPM (Shift 10, Ctrl 0,01). **Enkoder:** takt, naciśnięcie, miara, naciśnięcie = zmiana i od razu jej tempo.
- **Zmiana należy do kroku chain** (powtórzenie, takt sekcji, miara), więc przesuwa się razem z nim, a usunięcie kroku ją usuwa. Gdy krok
  albo sekcja się skróci, zmiany za końcem czekają i wracają po wydłużeniu.
- **Granie:** PLAY od dalszego kroku zaczyna w tempie, które tam obowiązuje, już w przedtakcie. Fill gra w tempie sprzed niego. Żądanie
  sekcji kończy chain, ale tempo zostaje do STOP. Pod tempem w górnej belce jest wtedy `CHAIN` zamiast `INT`.
- Pokrętło tempa i przeciąganie w górnej belce zmieniają wtedy tempo tylko do następnej zmiany albo do STOP; utwór zostaje bez zmian.
- Zmiany są w UNDO i w pliku projektu (blok `TEMP`). Starsza wersja programu otworzy taki plik, ale bez nich.

**Ścieżka INIT**

- **Zmiana INIT** ustawia od swojego miejsca brzmienie, głośność, panoramę, reverb i chorus jednej partii. Ustawia tylko to, co w niej
  wybrano, reszta zostaje bez zmian. Utwór może mieć 128 takich zmian.
- **Pola u góry:** BAR.BEAT przesuwa kursor o miarę, PART wybiera partię, dalej SOUND, VOLUME, PAN, REVERB i CHORUS. Wartość w nawiasie
  obowiązuje tu z wcześniejszej zmiany albo z PARTS / INIT; „—” znaczy, że nic jej nie ustala. Ruch pola w miejscu bez zmiany wstawia nową.
- **Lista pola** (przytrzymanie): „no change” usuwa wartość ze zmiany. SOUND pokazuje grupy brzmień, potem brzmienia; pozycja „List: …”
  zmienia listę (GM, GS, XG, SD1000 i te z karty).
- **Wiersz INIT** opisuje zmiany wybranej partii; krótkie kreski na dole to zmiany innych partii. Strzałki w górę i w dół przechodzą po
  zmianach wszystkich partii. ADD, DELETE, UNDO, enkoder i przynależność do kroku chain działają jak w TEMPO. Usunięcie partii usuwa jej zmiany.
- Liczbę taktów na ekranie zmienia tu MENU → „View: 16, 32 or 64 bars”.

### Ekran SONG / CHORDS

Przycisk CHORDS w SONG pokazuje akordy utworu nad taktami chain, po cztery takty w wierszu i 20 na stronie. Gdy chain gra, akordy
zmieniają się same, bez klawiatury. Słychać je tylko w sekcjach z włączoną harmonią i w partiach z regułą: patrz „Ekran HARMONY”.

- **Akord** obowiązuje od swojego miejsca (takt i miara) do następnego, także w następnych krokach chain. Utwór może mieć 512 akordów.
- **Wybór:** dotknięcie taktu wybiera miarę pod palcem. Drugie dotknięcie albo **ADD** wstawia tu ostatni zagrany akord, a gdy żadnego
  nie zagrano, ten, który tu obowiązuje, albo C. Dotknięcie wybranego akordu otwiera listę podstaw, a po niej listę typów.
- **Pola u góry:** BAR i BEAT przesuwają kursor, CHANGE przechodzi od akordu do akordu, dalej ROOT, TYPE i BASS (przeciąganie albo
  lista). Wartość w nawiasie obowiązuje tu z wcześniejszego akordu. „N.C.” na liście ROOT znaczy: bez akordu, patterny grają jak nagrane.
- **REC, gdy sekwencer stoi:** każdy akord zagrany na klawiaturze trafia w miejsce kursora, a kursor idzie dalej o STEP
  (1 lub 2 miary, 1 lub 2 takty). Klawiatura musi być źródłem akordów: patrz „Ekran INPUTS”.
- **REC, gdy chain gra** (PLAY): akord trafia w miarę, od której go słychać: w następną, a zagrany do 100 ms po mierze w tę miarę. Od pierwszego zagranego akordu do STOP chain nie gra swoich akordów,
  a te, które miniesz, znikają. Całe nagranie cofa jedno UNDO. REC kończy się też po wyjściu z ekranu.
- **MENU** (także przytrzymanie taktu): poprzedni i następny akord, „In every such section” (akordy z tego powtórzenia we wszystkich
  powtórzeniach tej samej sekcji), „Delete all chords”.
- **Klawisze:** strzałki = takt i wiersz, z Shift w bok = miara, Enter = ADD albo lista, Delete, R = REC, Home, End, PgUp, PgDn.
  **Enkoder:** takt, naciśnięcie = wybór, drugie = ADD albo lista; miarę wybiera się polem BEAT.
- **Granie:** PLAY od dalszego kroku zaczyna od akordu, który tam obowiązuje. Akord zagrany z klawiatury bez REC trwa do następnego
  akordu utworu. Przed pierwszym akordem utworu i poza chain liczy się tylko klawiatura.
- Akordy należą do kroku chain, tak jak zmiany tempa: przesuwają się i znikają razem z nim. Są w UNDO i w pliku projektu (blok `CHRD`);
  starsza wersja programu otworzy taki plik, ale bez nich.
- **Granie:** komunikaty wychodzą w swojej mierze, przed nutami. PLAY od dalszego kroku ustawia najpierw to, co tam obowiązuje. Na początku
  pętli i po STOP wracają wartości z PARTS / INIT, ale tylko te, które są tam ustawione: gdy partia ma „—”, instrument zostaje przy ostatniej zmianie.
- Edycja przy zatrzymanym utworze niczego nie wysyła; podczas grania słychać od razu zmianę, która właśnie obowiązuje.
- Duża zmiana brzmienia (bank, program i cztery poziomy) zajmuje na DIN około 6 ms na partię, więc zmiany wielu partii lepiej rozłożyć na kilka miar.
- W pliku projektu jest to blok `INIT`. Starsza wersja programu otworzy taki plik, ale bez tych zmian.

### Ekran startowy i numer wersji

Po włączeniu przez 2,5 s widać grafikę z numerem wersji. Projekt z karty wczytuje się w tym czasie, a gdy go nie ma, wbudowane demo; jedno i drugie czeka na start.
Palec, enkoder, przycisk USER albo komenda z klawiatury lub kontrolera zamyka grafikę wcześniej; START, sekcje i mute przy tym działają,
a dotknięcie i enkoder tylko ją zamykają. Komunikat ze startu („Opened: …”) pojawia się dopiero po niej.

- **Numer wersji** jest w jednym miejscu: `SEQH7_VERSION` w `app/version.h`. Ostatnia cyfra rośnie o jeden przy każdym scaleniu do `main`: 1.0.0-beta.1, 1.0.0-beta.2 itd., aż do 1.0.0.
- **Data kompilacji** (ekran INFO) zmienia się przy każdym budowaniu w CubeIDE: krok „pre-build” usuwa `version.o`. W symulatorze zmienia się
  tylko wtedy, gdy kompiluje się `app/version.c`.
- **Zmiana grafiki:** BMP 800×480, 24 bity, biała na jednolitym ciemnym tle, puste linie 430–470 (tam jest numer wersji), potem
  `splash2c obraz.bmp app/splash_data.c` (program z `tools/splash2c.c`). Zostaje sama jasność w 16 poziomach, około 35 KB we flashu.

### Ekran INFO (zakładka SYSTEM)

Wersja i data kompilacji, a pod nimi: płytka, procesor, zajęta pamięć zewnętrzna, wyświetlacz i dotyk, wolne miejsce na karcie, czas od
włączenia; po prawej projekt, wielkość utworu, liczba odebranych komunikatów MIDI, bajty MIDI zgubione na wyjściach, urządzenia USB
(bez hubów) z napięciem 5 V na CN18 i stan wyjścia słuchawkowego. Czerwone = błąd. Ekran tylko pokazuje; Esc albo BACK wraca do poprzedniego ekranu.
INFO zajęło miejsce planowanego widoku DISPLAY.

### Ekran FILES (zakładka SYSTEM) i karta SD

Projekty leżą na karcie microSD (FAT32 lub exFAT) w folderze `/seqh7/projects`, po jednym pliku `.sq7`. Plik zawiera sekcje,
patterny, partie (port, kanał, INIT, transpozycja, mute), metrum, tempo, tryb zmiany i ustawienia metronomu.
Foldery `projects`, `midi` i `ymstyle` powstają same po włożeniu karty. Projekty zapisane wcześniej wprost w `/seqh7` są wtedy przenoszone
do `projects` razem z `.bak`; gdy jest tam już inny projekt o tej nazwie, przenoszony dostaje numer. W `/seqh7` zostają listy `.ins`,
`devices.txt`, `inputs.txt`, `midimap.txt`, `import.txt` i `last.txt`.

- **SAVE** (na każdym ekranie też Ctrl+S) zapisuje otwarty projekt; poprzednia wersja zostaje jako `.bak`.
- **SAVE AS…** pyta o nazwę nowego projektu i podpowiada następny numer, np. „Bossa 02”; OK od razu ją przyjmuje. Zajętej nazwy nie
  nadpisuje, tylko pyta o inną. Znaki, których plik mieć nie może (`/ : * ?` itp.), zamienia na „-”.
- **RENAME…** zmienia nazwę projektu wybranego na liście razem z `.bak`, także otwartego; granie idzie dalej, a niezapisane zmiany zostają.
- **COPY** robi kopię pliku wybranego na liście z następnym numerem.
- **OPEN** zatrzymuje granie, a gdy utwór gra albo są niezapisane zmiany, najpierw pyta. Samo mute nie liczy się jako zmiana.
- **DELETE** po potwierdzeniu kasuje plik razem z `.bak`.
- **NEW** (też MENU na PLAY i FILES → „New empty project”) zakłada pusty projekt: 8 partii (Drums na kanale 10, pozostałe na 2–8),
  jedna sekcja 4 takty, 4/4, 120 BPM, bez patternów. Gdy utwór gra albo są niezapisane zmiany, najpierw pyta. Plik „New project”
  powstaje dopiero po SAVE i nigdy nie zastępuje innego. Działa też bez karty.
- **IMPORT…** (też MENU na PLAY i FILES → „Import a MIDI file”, „Import a Yamaha style”) pokazuje zamiast projektów pliki MIDI,
  drugie naciśnięcie style Yamahy, trzecie wraca do projektów. Pierwsze otwiera to, co było pokazane ostatnio, także po włączeniu
  zasilania (`import.txt` na karcie); gdy były to style, drugie pokazuje MIDI. Patrz niżej.
- EXPORT: „Coming soon”.

**Podfoldery.** W `projects`, `midi` i `ymstyle` można na komputerze założyć własne foldery, także jeden w drugim, i rozłożyć w nich pliki
(projekt przenosi się razem z jego `.bak`). Płytka sama folderów nie zakłada ani nie przenosi plików.

- Foldery są na początku listy, z ikoną. Dotknięcie wybiera, drugie (albo OPEN, Enter) otwiera. Wiersz „..” i BACK (Esc) wracają o jeden folder
  wyżej. PATH pokazuje całą ścieżkę. RENAME, COPY i DELETE działają tylko na projektach.
- Projekty, pliki MIDI i style pamiętają każde swój otwarty folder. Po włączeniu otwarty jest folder ostatniego projektu.
- **SAVE** zapisuje projekt tam, skąd go otwarto, bez względu na to, co pokazuje FILES. Nowy plik (SAVE AS, COPY, pierwszy SAVE po NEW albo
  IMPORT) powstaje w folderze, który pokazuje FILES.
- Ścieżka może mieć do 159 bajtów, nazwa folderu do 63; lista pokazuje do 128 wierszy projektów i 640 plików MIDI albo stylów. Foldery ukryte i z kropką na początku są pomijane.

#### Import pliku MIDI

Pliki `.mid`, `.midi` i `.kar` (format 0 i 1, do około 800 KB) kopiuje się do folderu `/seqh7/midi` na karcie. IMPORT… pokazuje ich listę;
drugie dotknięcie pliku, LOOK IN albo Enter otwiera ekran IMPORT. BACK (Esc) wraca do listy, a potem do projektów.

- Kafelki to **partie** znalezione w pliku: nazwa ścieżki, kanał i liczba nut. Dotknięcie zostawia partię poza importem, ALL i NONE
  działają na wszystkie. Gdy byłoby ich więcej niż 32, powstaje po jednej na kanał.
- **OUTPUT**: na którym instrumencie z DEVICES grają wszystkie partie. **SOUNDS**: czy brać banki i programy z pliku.
- **SPLIT**: podział na sekcje. „auto” bierze znaczniki (markers) z pliku, a gdy ich nie ma albo się nie nadają, najkrótszy podział od 8 taktów,
  który mieści się w 64 sekcjach. Takie same fragmenty stają się jedną sekcją z powtórzeniami w CHAIN.
- TEMPO, METER, BARS, SECTIONS i NOTES tylko pokazują. Dolna linia mówi, dlaczego importu nie da się zrobić (czerwona) albo na co uważać.
- **IMPORT** zakłada nowy projekt z nazwą pliku i pokazuje CHAIN; PLAY gra cały utwór. Gdy coś gra albo są niezapisane zmiany,
  najpierw pyta. Plik projektu powstaje dopiero po SAVE.

Ograniczenia: utwór ma jedno metrum, więc przy zmianach metrum nuty zostają na swoich miejscach, ale takty liczą się według pierwszego.
Zmiany tempa i brzmienia trafiają na najbliższą miarę taktu. SysEx i teksty karaoke są pomijane.

#### Import stylu Yamahy

Style (`.sty`, także `.prs`, `.sst`, `.pcs`, `.bcs`, `.fps`; formaty SFF1 i SFF2) kopiuje się do folderu `/seqh7/ymstyle`. Ekran jest ten sam co dla
pliku MIDI, tylko SPLIT nie działa, bo podział jest w stylu.

- **Sekcje** w kolejności: Intro, Main, Ending, Fill In. „Fill In AA” staje się fillem sekcji „Main A” itd.; pozostałe filly (np. „Fill In BA”)
  są osobnymi sekcjami. Intro przechodzi samo do Main o tej samej literze, Ending zatrzymuje sekwencer. CHAIN jest pusty, PLAY na ekranie PLAY albo SECTIONS zaczyna od pierwszej sekcji, czyli od „Intro A”, a gdy styl nie ma intro, od „Main A”.
- **Partie**: po jednej na kanał stylu, z nazwą tego, co grają (Rhythm 1, Rhythm 2, Bass, Chord 1, Chord 2, Pad, Phrase 1, Phrase 2).
  Styl może mieć osobne wersje partii dla różnych akordów: są to wtedy osobne partie i każda odzywa się tylko pod swoimi akordami.
- **Reguły harmonii** pochodzą z bloku CASM: akord źródłowy, sposób zmiany nut, najwyższy akord, zakres klawiszy i co robić z nutą, która
  brzmi przy zmianie akordu. Sekcja może mieć inną regułę niż reszta stylu. Plik bez CASM dostaje reguły zwykłe dla swoich kanałów.
- **One Touch**: zestawy stylu trafiają do OTS 1–4: głosy Right 1–3 jako R1–R3, z oktawą i włączeniem. Każde brzmienie to osobna partia bez
  patternu, nazwana jak brzmienie, na wolnym kanale. Gdy kanałów zabraknie, partie różnych zestawów dzielą kanał, a przywołanie zestawu
  wysyła jego brzmienia. Po imporcie prawa ręka gra zestaw OTS 1, a OTS LINK jest wyłączony. Głos Left jest pomijany.
- **SOUNDS**: „GM” bierze same numery brzmień, a perkusja gra na kanale 10; „Yamaha” zostawia banki i kanały z pliku; „no” nic nie wysyła (i pomija One Touch).
  Głośność, panorama, reverb i chorus trafiają do INIT. Każda sekcja zaczyna się z ustawieniami, jakie ma w stylu.

Pomijane: efekty i brzmienia z SysEx, Multi Pady i osobne reguły dla niskich i wysokich klawiszy (SFF2; brany jest
środkowy zakres). Partie gitarowe idą za akordem jak zwykłe akordy. Brzmienia Mega Voice nie mają odpowiedników w GM. Akord wybiera się z klawiatury,
patrz „Ekran INPUTS”; bez akordu styl gra w swoim akordzie źródłowym.

Po włączeniu otwiera się ostatnio używany projekt i czeka na start. Bez karty wczytuje się wbudowane demo i też czeka.
Wyjęcie karty nie przerywa grania. Nowa wersja powstaje obok starej (`.tmp`), jest odczytywana do sprawdzenia i dopiero
wtedy zastępuje starą, więc wyjęcie karty podczas zapisu zostawia starą albo nową wersję; resztę porządkuje
następne włożenie karty. W czasie zapisu zegar MIDI idzie dalej, ale klawiatura i kontroler czekają.

### Dotyk

Start/stop działa przy przyłożeniu palca, sekcje i mute też, gdy utwór gra. Pozostałe pola działają przy puszczeniu;
zsunięcie palca z pola przed puszczeniem nic nie robi. Kilka palców naraz = kilka mute naraz.

| Pole | Dotknięcie | Przytrzymanie 0,6 s |
|---|---|---|
| PLAY / STOP | start / stop | – |
| tempo | podpowiedź; przeciągnięcie w górę lub w prawo przyspiesza, w dół lub w lewo zwalnia (8 px = 1 BPM) | – |
| SWITCH | zmiana sekcji: takt / koniec sekcji | – |
| CLICK | metronom wł./wył. | następne wyjścia (MIDI + słuchawki → MIDI → słuchawki) |
| NEXT | anuluj żądanie sekcji | – |
| FILL | fill bieżącej sekcji | – |
| sekcja 1–16 | żądanie sekcji | przy zatrzymanym: ta sekcja na ekranie SECTIONS |
| SECTIONS 1–8, 9–16… | rząd sekcji dla klawiszy i kontrolera; błękitne: następne 16 | poprzednie 16 |
| partia 1–32 | mute | przy zatrzymanym: ta partia na ekranie PARTS |
| 1–8, 9–16… | rząd partii dla klawiszy i kontrolera; błękitne: partie 17–32 i z powrotem | – |
| utwór, zakładka SYSTEM | ekran FILES | – |
| plik na liście | wybór, drugie dotknięcie = OPEN | – |
| SECTIONS: pattern, nazwa sekcji | wybór, drugie dotknięcie = otwarcie | menu |
| SECTIONS: przesunięcie palcem po tabeli | w górę / w dół = strona, w lewo / w prawo = bank partii | – |
| SECTIONS, CHAIN: krok, „+” | wybór, drugie dotknięcie = przejście do kroku; „+” dopisuje wybraną sekcję | menu kroku |
| SECTIONS, CHAIN: pole po prawej | następne 8 kroków | ekran SONG |
| SECTIONS: pole u góry | staje się aktywne; przeciąganie zmienia wartość | TYPE, FILL: lista do wyboru |
| PARTS: partia | wybór; „+ NEW” = nowa partia | menu |
| PARTS: przesunięcie palcem po partiach | w lewo / w prawo = bank partii | – |
| PARTS: pole u góry | staje się aktywne (MUTE przełącza); przeciąganie zmienia wartość | lista do wyboru |
| PATTERN, ROLL: nuty | kursor, drugie dotknięcie wstawia albo usuwa nutę; kończy wybór kilku nut | ramka: przeciągnięcie wybiera nuty, bez ruchu nuta pod palcem do wyboru albo z niego |
| PATTERN, LIST: wiersz | wybór zdarzenia i pola komórki; przesunięcie palcem przesuwa listę z wyborem | wybór i menu (Insert / Delete event) |
| PATTERN, LIST: ▲ ▼ PAGE, − + | strona w górę / w dół; zmiana aktywnego pola | pierwsze / ostatnie zdarzenie |
| SONG: krok | wybór, drugie dotknięcie = chain gra od niego | wybór i menu |
| SONG: przesunięcie palcem po krokach | w górę / w dół = rząd | – |
| SONG: PLAY / STOP w rogu, ADD | chain od wybranego kroku; dodaj sekcję z SECTIONS | – |
| TRACKS: takt | wybór, drugie dotknięcie = PATTERN | i przesunięcie: zakres taktów |
| TRACKS: przesunięcie palcem | w bok = strona taktów, w górę / w dół = bank partii | – |
| CONTROL: takt | wybór, drugie dotknięcie = zmiana tempa albo INIT | wybór i menu |
| CONTROL: przesunięcie palcem w bok, pole BARS | strona taktów | pole BARS: poprzednia strona |
| TRACKS: pole BARS | następna strona | poprzednia strona |
| UNDO | cofnij | ponów |
| MENU | otwórz / zamknij menu | – |
| BACK | zamknij pytanie, menu albo warstwę, potem wróć do ekranu, z którego się przyszło; na końcu drogi jest PLAY | – |
| MIXER (na PLAY w miejscu BACK) | otwórz MIXER | – |
| pozycja, urządzenia, pozostałe zakładki | „Coming soon” | – |

### Enkoder

Enkoder z przyciskiem obsługuje cały ekran bez dotyku. Ramka chodzi po tych samych miejscach, których używa palec:

| Poziom | Obrót | Naciśnięcie | Przytrzymanie (0,6 s) |
|---|---|---|---|
| obszar: górna belka, pola, środek, prawa kolumna, zakładki | następny obszar | wejście | BACK |
| wiersz (gdy miejsc jest ponad 20, np. partie, tabela, chain) | następny wiersz, na końcu następna strona | wejście | obszary |
| miejsce | następne miejsce | jak dotknięcie; na polu i na tempie: zmiana wartości | poziom wyżej |
| wartość (biała ramka) | zmiana, szybki obrót ×4 | koniec | koniec |

- **ROLL:** obrót przesuwa kursor w czasie, po naciśnięciu wybiera wysokość, a następne naciśnięcie wstawia albo usuwa nutę.
- **TRACKS:** obrót wybiera partię, po naciśnięciu takt, a następne naciśnięcie otwiera pattern. Zakres taktów: pola FROM i TO.
- **LIST:** obrót wybiera zdarzenie, naciśnięcie przechodzi do jego pól.
- **Menu, listy i pytania:** obrót wybiera, naciśnięcie wykonuje, przytrzymanie zamyka. Pytanie zaczyna się na CANCEL.
- Pasek na dole mówi, co enkoder teraz robi. Dotknięcie ekranu chowa ramkę.
- **Po dotknięciu enkoder rusza od tego miejsca**, już pierwszym obrotem: pole z wartością, tempo i suwak w MIXER zmienia, a z pliku, partii,
  komórki albo przycisku przechodzi do następnego. W ROLL, LIST, TRACKS i CONTROL przesuwa kursor. Trwa to do zmiany ekranu; PLAY/STOP nie przeszkadza.
  Po dotknięciu górnej belki (poza tempem) i zakładek pierwszy obrót tylko pokazuje ramkę.
- **Lista plików:** plik pod ramką jest od razu wybrany, naciśnięcie go otwiera.
- W symulatorze enkoderem jest kółko myszy, a jego przyciskiem środkowy przycisk.

**Podłączenie** (EC11 albo KY-040, złącze Arduino):

| Enkoder | Płytka |
|---|---|
| A (CLK) | D3 = PD12 (TIM4_CH1) |
| B (DT) | D5 = PD13 (TIM4_CH2) |
| przycisk (SW) | D4 = PF2 |
| masa (GND, w EC11 też drugi styk przycisku) | GND |
| + (tylko KY-040) | **3,3 V**, nie 5 V |

Piny mają włączone podciąganie, więc sam EC11 nie potrzebuje rezystorów. Gdy obrót działa odwrotnie, zamień A z B albo przestaw
`ENC_REVERSED` (teraz 1) w `port_stm32/seq_app.c`; gdy trzeba obrócić o dwa ząbki na jeden krok, ustaw tam `ENC_COUNTS` na 2.
Jeśli MIDI shield ma własne przyciski na D2–D4, przycisk na D4 działa też jak przycisk enkodera.

### Klawiatura

| Klawisz | Funkcja |
|---|---|
| Spacja | start / stop |
| Ctrl+Spacja | PANIC: na każdym kanale puszcza pedał sustain (CC 64), ucina dźwięk (CC 120) i wyłącza nuty (CC 123) |
| F1–F8 | sekcja 1–8 w banku |
| F9 / F10 | poprzedni / następny bank sekcji (puste są pomijane) |
| F11 | fill bieżącej sekcji |
| F12, Ctrl+1–6 | ekran PLAY, ekrany 1–6 |
| ← / → | poprzednia / następna sekcja; FILES: 6 plików wstecz / dalej |
| Delete | anuluj żądanie sekcji; FILES: skasuj plik (i potwierdź) |
| Enter | FILES: otwórz |
| Ctrl+S | zapisz projekt |
| 1–8 | mute partii 1–8 w banku |
| 9 / 0, PgUp / PgDn | poprzedni / następny bank partii (Home / End = pierwszy / ostatni) |
| ↑ ↓, + − | tempo ±1 BPM (Shift ±10, Ctrl ±0,01); ↑ ↓ na FILES: wybór pliku |
| R | nagrywanie: przygotuj / zakończ (ekran PATTERN) |
| T | zmiana sekcji: takt / koniec sekcji |
| K / L | metronom wł./wył. / wyjścia |
| X | ekran MIXER |
| I | ekran INIT wybranej partii |
| C | CHORDS: strefa akordów wyłączona / z powrotem (patrz „Ekran INPUTS”) |
| Shift+1–4 | prawa ręka R1–R4: włącz / wyłącz |
| Shift+5–8 | One Touch: przywołaj OTS 1–4 |
| Ctrl+Z / Ctrl+Y | cofnij / ponów zmianę utworu |
| M | menu (strzałki, Enter) |
| Esc | wstecz (anuluj pytanie, zamknij menu albo warstwę, wróć do poprzedniego ekranu) – **nie zatrzymuje już grania** |

Na ekranie SECTIONS inaczej działają:

| Klawisz | Funkcja |
|---|---|
| strzałki, Home / End, PgUp / PgDn | kursor, pierwszy / ostatni wiersz, strona (w warstwie sekcji: poprzednia / następna sekcja) |
| Enter | otwórz (puste pole: nowy pattern) |
| Insert / Delete | nowy / usuń: pattern, a na nazwie sekcja |
| Ctrl+C, Ctrl+X, Ctrl+V | kopiuj, wytnij, wklej pattern |
| `[` `]` | poprzednie / następne pole do zmiany |
| + − | zmień wartość pola (Shift ±10) |

Na ekranie PARTS: strzałki, Home / End i PgUp / PgDn wybierają partię, Enter otwiera listę wartości pola,
Insert = nowa partia, Delete = usuń partię, `[` `]` i + − jak na SECTIONS.

### Ekran MAPPING (zakładka SYSTEM): MIDI learn

Pad, przycisk albo klawisz dowolnego urządzenia USB-MIDI albo klawiatury na wejściu MIDI IN (DIN) może dostać jedną z 49 funkcji: sekcje 1–8 banku, transport,
bank sekcji, FILL, CANCEL, SWITCH, CLICK, bank partii, UNDO, wszystkie nuty off, mute i wybór partii 1–8, prawa ręka R1–R4, One Touch 1–4, CHORDS.

1. SYSTEM → MAPPING, dotknij funkcji, np. SECTION 1 (cyjan).
2. LEARN albo drugie dotknięcie funkcji: pole robi się bursztynowe („press it”).
3. Naciskaj pady po kolei: każdy trafia do następnej funkcji, na końcu rzędu nauka sama się kończy. Można też dotknąć innej
   funkcji i nauczyć tylko ją. STOP LEARNING, BACK albo wyjście z ekranu kończy naukę.

- Uczą się nuty, CC (przycisk: wartość od 64) i Program Change; liczy się też kanał, port i urządzenie. Przycisk, który wysyła
  odwrotnie, 0 przy naciśnięciu i 127 przy puszczeniu (transport Behringera MOTÖR), też działa od razu po naciśnięciu. Pokręteł i suwaków
  nauczyć się nie da.
- Nauczony pad już nie gra i nie nagrywa się; pozostałe grają jak dotąd. Ma pierwszeństwo przed wbudowaną mapą.
- Jeden pad ma jedną funkcję: nauczony ponownie przechodzi do nowej. CLEAR kasuje wybraną, CLEAR ALL wszystkie (pyta).
- Zapis jest na karcie (`midimap.txt`), wspólny dla wszystkich projektów, sekundę po zmianie. Bez karty mapa działa do
  wyłączenia i zapisze się po jej włożeniu.
- Wejście DIN nie wie, co jest do niego podłączone: funkcje zostają też po zmianie klawiatury (DEVICE pokazuje „MIDI IN”). To samo
  urządzenie przełączone z DIN na USB trzeba nauczyć od nowa.
- Symulator uczy się z wejścia kontrolera (`--in NAZWA`) i z klawiatury (`--keys NAZWA`).

### Ekran DEVICES (zakładka SYSTEM): urządzenia i instrumenty logiczne

Partie nie grają wprost na portach, tylko na **instrumentach**. Dzięki temu projekt nie zależy od kolejności podłączania.

- **Wyjście** to OUT-A albo port MIDI urządzenia USB. Po podłączeniu od razu jest instrumentem 1:1 o swojej nazwie
  („Volca Beats”, przy kilku portach „… p1”, „… p2”), z kanałem partii. Takiego nie da się zmienić, tylko skopiować.
- **Instrument własny** („+ NEW INSTRUMENT”) ma do 6 stref. Strefa: OUTPUT, CHANNEL (1–16 albo „of part”), LOW KEY i HIGH KEY,
  TRANSP. (po wybraniu strefy, −96…+96), SENDS (all / no sound = bez wyboru brzmienia / notes = same nuty). Zdarzenie partii
  idzie do każdej strefy, w której się mieści; CC i brzmienia do wszystkich, które je przyjmują.
- Przykład: *Percussions* = strefa 1: Ketron SD100, kanał 10, C-1–C1; strefa 2 („+ ADD ZONE”, zaczyna się nad poprzednią):
  Volca Beats, kanał 1, C#1–G9, TRANSP. −24. Potem PARTS → OUTPUT → Percussions. C4 = nuta 60.
- MENU: nowy, kopia, usuń, zmień nazwę, dodaj i usuń strefę. Instrumentu, na którym gra partia, nie da się usunąć.
  Tak samo usuwa się urządzenie, którego już nie będzie: musi być odłączone i nie może go używać partia ani strefa. Podłączone
  ponownie wróci jako nowe. UNDO nie dotyczy tego ekranu.
- **CLOCK:** MIDI Clock, Start i Stop dla całego wyjścia, każde włącza się osobno. Wybierz wyjście i dotknij **MIDI CLOCK**
  pod nim (w instrumencie własnym: pole CLOCK, dotyczy wyjścia wybranej strefy). Wyjścia z zegarem mają na liście „output + clock”.
  Na początku włączony jest tylko OUT-A, bo Start uruchomiłby własny pattern automatu perkusyjnego. Włączony w trakcie grania
  (albo urządzenie podłączone w trakcie) dostaje Start na początku następnego taktu, wyłączony od razu Stop. Zegar idzie tylko
  podczas grania. Ustawienie zapisuje się w `devices.txt`.
- **Rozpoznawanie:** po producencie, modelu, numerze seryjnym i numerze portu. Dwa takie same urządzenia bez numeru
  seryjnego rozróżnia gniazdo w hubie. Nieobecne wyjście jest czerwone, a jego partie milczą. Po podłączeniu w trakcie grania
  gra dalej i dostaje INIT swoich partii.
- **Zapis:** `devices.txt` na karcie, wspólny dla projektów, sekundę po zmianie. Projekt pamięta instrumenty po nazwie i ma ich
  kopię: na innym urządzeniu sam je odtworzy; gdy jest już instrument o tej nazwie, obowiązuje ten z karty.
- Limity: 16 wyjść (nieużywane ustępują nowym), 64 instrumenty. Syntezator, który przez pół sekundy nie odbiera danych,
  traci to, co czekało; inne wyjścia grają dalej. Pasek pokazuje wtedy
  „… takes no MIDI: NAK … ERR … HUB … STALL …” (liczniki od włączenia), a przy zalewie danych „… sends … messages a second”.
  nanoKONTROL nie jest wyjściem.
- Klawisze: ↑ ↓ instrument, ← → strefa, `[` `]` pole, + − zmiana, Enter lista, Insert dodaje i Delete usuwa strefę.

### Ekran METRONOME (zakładka SYSTEM)

Kiedy klika metronom, na czym i czym. Wszystko zapisuje się w projekcie.

- CLICK (rec only, always, off) i COUNT-IN (off, 1 bar, 2 bars) to te same pola co w PATTERN → RECORD. Odliczanie klika zawsze.
- OUTPUT: syntezator i słuchawki płytki, sam syntezator albo same słuchawki. To samo co L i przytrzymane CLICK.
- SYNTH: instrument z ekranu DEVICES, CHANNEL: jego kanał, ACCENT i BEAT: nuta pierwszej i pozostałych miar, LEVEL: głośność całości.
- Każda zmiana dźwięku od razu się odzywa, gdy sekwencer stoi. Tak samo działają HEAR THE ACCENT i HEAR THE BEAT.
- Metronom nie jest partią: nie nagrywa się, a MUTE i SOLO go nie dotyczą.
- Projekt zapisany przed wersją z tym ekranem oraz import dostają metronom na syntezatorze pierwszej partii z kanałem 10.
- Instrumentu, na którym gra metronom, nie da się usunąć.
- Klawisze: ← → pole, + − zmiana, Enter lista.

### Ekran INPUTS (zakładka SYSTEM): klawiatury i akordy

Lista urządzeń, z których przychodzą nuty: MIDI IN (DIN) i każde urządzenie USB z wyjściem MIDI (bez nanoKONTROL). Każde może
być **źródłem harmonii**: jego klawisze wybierają wtedy akord, za którym idą patterny.

- **CHORDS**: włącza źródło; to samo robi drugie dotknięcie wiersza. Może ich być kilka, liczy się ostatni akord.
- **LOW KEY, HIGH KEY**: klawisze, z których czytany jest akord (na początku C-1–F#3). Gdy pole jest wybrane (miga ramka), klawisz
  naciśnięty na klawiaturze ustawia granicę.
- **Klawisz C albo funkcja CHORDS w MAPPING** wyłącza CHORDS wszystkich wejść naraz, np. do nagrywania partii całą klawiaturą, a drugi raz
  włącza je tak, jak były. Po włączeniu zasilania z wyłączonymi akordami włącza wejście, które ma własne ustawienia, a jeśli żadne: pierwszą klawiaturę USB.
- **KEYS**: „silent” = klawisze akordu tylko wybierają akord, „play” = także grają i się nagrywają. Pozostałe klawisze zawsze grają.
- **FINGERS** (przytrzymanie wiersza otwiera listę):

| Sposób | Co nacisnąć |
|---|---|
| single | jeden klawisz = dur; z czarnym po lewej: moll; z białym po lewej: 7; z oboma: m7 |
| fingered | wszystkie nuty akordu, w dowolnym przewrocie |
| multi | jedno z tych dwóch |
| on bass | jak fingered, najniższy klawisz to bas (E G C = C/E) |
| full | akordy z całej klawiatury; ustaw zakres na całość i KEYS na „play” |

Akord zostaje po puszczeniu klawiszy, aż przyjdzie następny. Zmienia się od razu, także w środku nuty. Jest szukany 8 ms po ostatnim
naciśniętym klawiszu, bo palce nigdy nie trafiają równocześnie; puszczane klawisze liczą się tylko tuż po naciśnięciu innych i tylko
te z poprzedniego akordu (akordy łączone): palec, który zejdzie z Gm pierwszy, nie zrobi z niego G5. Sama kwinta albo oktawa czeka 40 ms, bo tercja może się spóźnić. Podczas grania nowy akord
wchodzi dokładnie na najbliższej mierze: po wszystkich note off, przed nowymi nutami; do tego czasu jego nazwa na belce jest bursztynowa. Akord zagrany
do 100 ms po mierze (w szybkim tempie najwyżej ćwierć miary) liczy się jeszcze do niej: wchodzi od razu, a nuty, które zaczęły się na tej mierze
i jeszcze brzmią, grają od nowa w nowym akordzie. Późniejszy czeka do następnej miary. Nazwa akordu jest na górnej belce, na PLAY też dużą czcionką, a na INPUTS na dole. Otwarcie projektu albo wyłączenie
wszystkich źródeł kasuje akord. Za akordem idą tylko sekcje z włączoną harmonią i partie z regułą: patrz „Ekran HARMONY”.

Ustawienia są w `inputs.txt` na karcie, wspólne dla projektów. Urządzenie rozpoznawane jest jak w DEVICES; odłączone zostaje na liście,
gdy ma inne ustawienia niż początkowe. Klawisze: ↑ ↓ wejście, ← → pole, + − zmiana, Enter lista. W symulatorze klawiatura z `--keys` to MIDI IN.

### M-Audio Oxygen Pro Mini

Klawisze, koła i pedał grają i nagrywają się jak z każdej klawiatury USB-MIDI, a transport steruje sekwencerem. Pady grają nuty,
dopóki nie dostaną funkcji w SYSTEM → MAPPING.

| Oxygen | Funkcja |
|---|---|
| PLAY, STOP, RECORD | start, stop (drugi raz: wszystkie nuty off), nagrywanie |
| `<<`, `>>` | poprzednia, następna sekcja |
| LOOP | SWITCH: BAR / END |
| BANK `<`, `>` (Mackie, Ableton) | bank sekcji |

To, co wysyła transport, zależy od DAW wybranego na klawiaturze (przytrzymany DAW/PRESET). Rozumiane są: Mackie Control,
User DAW (kanał 16, CC 112–117), Ableton (CC 110–119), MMC oraz MIDI Start/Stop; nie HUI (Pro Tools).
Inne przyciski przypisuje się w MAPPING. Rozpoznanie: M-Audio (VID 0x0763) z co najmniej 3 portami MIDI.
Wbudowana mapa działa tylko na płytce.

### nanoKONTROL

| Funkcja | nanoKONTROL (1. generacja) | nanoKONTROL2 |
|---|---|---|
| sekcja 1–8 w banku | górne 1–8 | S1–S8 |
| następny bank sekcji | górny 9 | MARKER ◀ ▶ (poprzedni / następny) |
| mute 1–8 w banku | dolne 1–8 | M1–M8 |
| następny bank partii | dolny 9 | TRACK ◀ ▶ (poprzedni / następny) |
| poprzednia / następna sekcja | REW / FF | REW / FF |
| start, stop | PLAY, STOP (przy zatrzymanym: wszystkie nuty off) | tak samo |
| nagrywanie: przygotuj / zakończ | REC | REC |
| wybór partii do edycji i nagrywania | – | R1–R8 |
| tryb zmiany | LOOP (przy puszczeniu) | CYCLE |
| metronom wł./wył. | LOOP przytrzymany 0,6 s | MARKER SET (przy puszczeniu) |
| tempo | pokrętło 9 (±1 BPM na krok), suwak 9 tylko przy zatrzymanym | SET + pokrętło 8 |
| SECTIONS: pola NAME–HOTKEY | pokrętła 1–8 | pokrętła 1–8 |
| PARTS: pola NAME–INPUT | pokrętła 1–8 | pokrętła 1–8 |
| PATTERN: rząd pól | pokrętła 1–8 | pokrętła 1–8 |
| MIXER: PAN, REVERB albo CHORUS partii banku | pokrętła 1–8 | pokrętła 1–8 |
| PLAY: pan partii banku | pokrętła 1–8 | pokrętła 1–8 |
| głośność partii banku (poza PATTERN) | suwaki 1–8 | suwaki 1–8 |
| PATTERN: dynamika 8 kroków | suwaki 1–8 | suwaki 1–8 |

Pokrętła działają różnicą położenia, więc pierwszy ruch po podłączeniu tylko ustala punkt odniesienia.
Model jest wybierany po PID USB (0x0117 = nanoKONTROL2, inny PID Korga = pierwszy model). Mapy zakładają fabryczną
scenę (w 1. generacji scenę 1), CC na dowolnym kanale i przyciski w trybie momentary.

## Metronom z płytki (gniazdo słuchawkowe)

Wyjście „urządzenie” metronomu (FR-034) gra na kodeku WM8904 płytki – gniazdo słuchawkowe.
I2S6 (MCK PA3, CK PA5, WS PA4, SDO PB5), zegar z PLL3Q 50 MHz → MCLK 12,5 MHz, fs ≈ 48,8 kHz,
bez DMA (przerwanie SPI6 dopełnia FIFO). Dźwięk jak w symulatorze: gasnący sinus
1760 Hz (akcent) / 1100 Hz. Włączanie: K na klawiaturze, przytrzymany LOOP (nanoKONTROL) albo SET (nanoKONTROL2),
wybór wyjść: L (MIDI + słuchawki → MIDI → słuchawki).

## Następne kroki

Dopiero po wersji 1.0 (co jest do zrobienia przed nią, mówi „Stan: beta”):

1. SysEx w klipach, EXPRESSION i dowolne CC, zmiany metrum.
2. FreeRTOS: zadania UI / pliki / USB, sekwencer zostaje w przerwaniu timera.
3. Eksport SMF na kartę, dokładanie ścieżek z pliku MIDI do sekcji otwartego projektu.
4. USB: device MIDI na CN17 (FS).
