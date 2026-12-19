# SeqH7 – projekt UX

Odpowiedź na „SeqH7 – brief UX dla agentów projektowych”. Rozdziały 1–9 odpowiadają sekcji 7 briefu.

Makiety w `makiety/` są narysowane w skali 1:1 (800×480). Współrzędne wszystkich stref każdej makiety są w [`makiety/strefy.csv`](makiety/strefy.csv). Makiety i tabela powstają z jednego pliku, `makiety/generator.html`, więc się nie rozjadą.

**Język.** Wszystkie napisy interfejsu (zakładki, parametry, komunikaty, okna) są po angielsku. Po polsku jest tylko ten opis i podpisy stanów na planszy `03-stany.svg`. Polskie litery zostają w czcionkach, bo nazwy sekcji, partii i projektów wpisuje użytkownik. Liczby mają kropkę dziesiętną (120.00), a jednostki na ekranie to `bar`, `beat` i `tick`.

## 1. Koncepcja

1. **Ekran jest przedłużeniem nanoKONTROL.** Cały interfejs stoi na siatce 9 kolumn po 88 px. Kolumna 1–8 to pasek 1–8 kontrolera, kolumna 9 to pasek 9.
2. **Przyciski zawsze grają, pokrętła zawsze edytują.** Górne przyciski (i F1–F8) wybierają sekcje, dolne (i cyfry 1–8) wyciszają partie, na każdym ekranie. Pokrętła 1–8 sterują tym, co akurat jest na ekranie w rzędzie parametrów.
3. **Nawigacja to 6 stałych zakładek na dole:** PLAY, SECTIONS, PATTERN, SONG, PARTS, SYSTEM. Zakładka ma najwyżej 6 widoków w kolumnie 9. Nad widokiem może leżeć jedna warstwa (wartość, klawiatura, menu, potwierdzenie).
4. **BACK ma jedno znaczenie:** zamknij warstwę, a gdy jej nie ma, wróć do PLAY. Z każdego miejsca do grania jest jedno dotknięcie.
5. **Górna belka jest zawsze ta sama,** więc start/stop, pozycja, tempo i sekcja oczekująca są widoczne i dostępne także w trakcie edycji.
6. **PLAY pokazuje wszystkie 32 partie naraz,** każdą jako pole mute 88×48. Bank 8 partii dotyczy tylko kontrolera i klawiszy, nie ekranu.
7. **Od QY700** bierze listę zdarzeń, joby, Track View, efekty odtwarzania i układ „kolumna = ścieżka”. Różni się tym, że nie ma kursora chodzącego po całym ekranie ani trybów Song/Pattern o osobnej obsłudze.
8. **Od aranżera** bierze sekcje z fillem i duże pole „co gra / co będzie”. Różni się tym, że sekcji jest do 64, nazwy są własne, a każda partia ma swoją długość pętli.
9. **Z Mobile Music Sequencer** (obrazki referencyjne) bierze macierz partie × sekcje, rząd sekcji, edytor akordów i cofanie zawsze pod ręką. Nie bierze faktur, gradientów ani małych przycisków M/S.

## 2. Mapa ekranów

```mermaid
flowchart TD
  P["1 PLAY (ekran główny)"]
  P <--> S["2 SECTIONS"]
  P <--> T["3 PATTERN"]
  P <--> G["4 SONG"]
  P <--> R["5 PARTS"]
  P <--> Y["6 SYSTEM"]
  S -->|2. dotyk klipu| T
  S -->|2. dotyk nazwy sekcji| S1(["warstwa SECTION: 32 partie"])
  S1 -->|2. dotyk partii| T
  T --> T1[ROLL] & T2[STEPS] & T3[LIST] & T4[JOB] & T5[RECORD]
  G --> G1[CHAIN] & G2[CONTROL] & G3[TRACKS] & G4[CHORDS]
  R --> R1[PARTS] & R2[MIXER] & R3[INIT] & R4[PLAY FX]
  Y --> Y1[FILES] & Y2[METRONOME] & Y3[MIDI/SYNC] & Y4[MAPPING] & Y5[DEVICES] & Y6[DISPLAY]
  W(["Warstwy nad każdym ekranem: VALUE, KEYBOARD, MENU, CONFIRM"])
```

Przejścia: każda zakładka jest osiągalna z każdej innej jednym dotknięciem. Zakładka pamięta ostatni widok i wybór. Odtwarzanie nigdy nie zatrzymuje się przy nawigacji (wyjątek: OPEN projekt, z pytaniem).

| Ekran / widok | Co obsługuje | FR | Etap |
| --- | --- | --- | --- |
| PLAY | sekcje, fill, mute 32 partii, aktywność MIDI, transport | 012, 014–018, 022–025 | 1 |
| SECTIONS | macierz sekcje × partie, długości, fill, kopiowanie klipów; pasek kolejności CHAIN | 014–016, 019, 021–023, 033 | 2 (pasek: 4) |
| SECTIONS / warstwa SECTION | jedna sekcja: wszystkie 32 partie, długości, polimetria | 014–016, 019, 021–023 | 2 |
| PATTERN / ROLL, pasmo | nuty, dynamika, pitch bend, CC | 002, 013, 026–029 | 3 |
| PATTERN / STEPS | kroki perkusji, dynamika | 026–029 | 3 |
| PATTERN / LIST | wszystkie zdarzenia, też Program Change i SysEx | 002, 026–029 | 3 |
| PATTERN / JOB | kopiuj, wstaw, usuń, transponuj, kwantyzacja, humanizacja | 026–029 | 3 |
| PATTERN / RECORD | Replace, Overdub, Punch, Step, przedtakt | 026–029, 034 | 3 |
| SONG / CHAIN | lista sekcji z powtórzeniami | 033, 031 | 4 |
| SONG / CONTROL | tempo, metrum, zmiany sekcji, akordy, wywołania INIT | 003, 008–011, 017 | 4 |
| SONG / TRACKS | Track View: partie × takty | 026–029, 031 | 4 |
| SONG / CHORDS | Chord Track, transpozycja | 032 | 4 |
| PARTS / PARTS | port, kanał, przypisane INIT, parametry | 001, 005–012 | 2 |
| PARTS / MIXER | głośność, pan, CC, mute 8 partii banku | 012 | 2 |
| PARTS / INIT | biblioteka i edytor INIT, ręczne wysłanie | 005–011, 020 | 2 |
| PARTS / PLAY FX | efekty odtwarzania per partia | 026–029 | 3 |
| SYSTEM / FILES | projekt, import SMF 0/1, import/eksport INIT JSON | 020, 030 | 2 (SMF: 4) |
| SYSTEM / METRONOME | wszystkie ustawienia klika | 034 | 2 |
| SYSTEM / MIDI/SYNC | Clock, MTC, master/slave, filtry, thru | 025 | 2 (slave, MTC: 4) |
| SYSTEM / MAPPING | mapa kontrolera, learn, sekcje przez MIDI | 017 | 2 |
| SYSTEM / DEVICES | stan USB, MIDI IN, SD; monitor MIDI 2×16 kanałów, ostatnie zdarzenia, licznik przepełnień | – | 2 |
| SYSTEM / DISPLAY | jasność, miganie, czas komunikatu, tryb sceniczny | – | 2 |

Brief podaje zakresy FR-005–011 i FR-026–029 łącznie, bez treści pojedynczych numerów, dlatego przypisuję je grupowo. FR-004 w briefie nie występuje.

## 3. Ekran główny (PLAY)

![PLAY: gra, sekcja oczekuje](makiety/01-play.svg)

### 3.1 Siatka, czcionki, kolory

**Siatka.** Kolumna `c` zaczyna się w `x = 4 + 88·(c−1)`. Strefa dotyku ma 88 px, pole widoczne 84 px (przerwa 4 px należy do strefy po lewej). Wszystkie cele dotykowe na makietach mają co najmniej 48×48 px.

**Rama wspólna dla wszystkich ekranów:**

| Pas | y | h | Treść |
| --- | --- | --- | --- |
| Belka górna | 0 | 52 | transport i stan, zawsze |
| Treść | 56 | 348 | zależnie od ekranu |
| Pasek kontrolera / komunikat | 406 | 24 | czym sterują pokrętła i suwaki; komunikat zastępuje go na 2 s |
| Pas dolny | 432 | 48 | 6 zakładek, UNDO, MENU, BACK |

**Czcionki bitmapowe o stałej szerokości**, cztery rozmiary (komórka znaku):

| Rozmiar | Komórka | Na ekranie 5" | Użycie |
| --- | --- | --- | --- |
| 16 | 8×16 | 2,2 mm | etykiety, numery, opisy |
| 24 | 12×24 | 3,3 mm | wartości, nazwy sekcji, komunikaty |
| 32 | 16×32 | 4,4 mm | pozycja, licznik taktów |
| 48 | 24×48 | 6,5 mm | sekcja grana i następna, licznik oczekiwania |

Zestaw znaków: ASCII, ĄĆĘŁŃÓŚŹŻ i małe, `→ ← – — − × · … ≠ ± „ ”`. Trójkąty i kwadraty są rysowane jako figury. W polu 84 px mieści się 10 znaków 16 px albo 6 znaków 24 px; dłuższa wartość przechodzi na 16 px. Nazwa na PLAY i w polach to pierwsze znaki pełnej nazwy (do 12 znaków).

**Kolory.** Każdy kolor ma jedno znaczenie na wszystkich ekranach:

| Kolor | RGB | RGB565 | Znaczenie |
| --- | --- | --- | --- |
| zielony | `#20D060` | `0x268C` | gra teraz (transport, sekcja, głowica, poziom) |
| bursztynowy | `#F8B000` | `0xFD80` | czeka, nastąpi |
| fioletowy | `#B868F8` | `0xBB5F` | fill |
| czerwony | `#F84040` | `0xFA08` | nagrywanie, błąd, operacja niszcząca |
| błękitny | `#20C8F8` | `0x265F` | fokus: aktywny parametr, wybór, zasięg kontrolera |
| biały | `#F8FCF8` | `0xFFFF` | tekst, otwarty widok, bieżący takt |
| jasnoszary | `#C8D4D8` | `0xCEBB` | nuty, dane, dynamika |
| szary tekst | `#A0ACB0` | `0xA576` | etykiety, stan wyłączony |
| ciemny tekst | `#68747C` | `0x6BAF` | puste miejsca |
| linie | `#485058` | `0x4A8B` | ramki, podziałka |
| panel 2 / panel 1 / tło | `#283038` / `#182028` / `#080C10` | `0x2987` / `0x1905` / `0x0862` | przycisk / pole / tło |

Na zielonym, bursztynowym, fioletowym i błękitnym tle tekst jest czarny. Żaden stan nie opiera się tylko na kolorze: mute ma napis MUTE i ramkę zamiast wypełnienia, fill literę F, oczekiwanie strzałkę i licznik.

### 3.2 Strefy

| Strefa | x, y, w, h | Treść (czcionka) | Dotyk | Przytrzymanie 0,6 s |
| --- | --- | --- | --- | --- |
| T1 transport | 4, 0, 88, 52 | ikona 20 px, PLAY / STOP / REC (16) | start/stop | – |
| T2 pozycja | 92, 0, 176, 52 | takt.miara (32), pola miar 14×16 co 18 px; w edycji po zatrzymaniu też tik | przejdź do pozycji | na początek |
| T3 tempo | 268, 0, 88, 52 | 120.00 (24), metrum i źródło zegara INT / EXT / MTC (16) | warstwa VALUE | TAP |
| T4 projekt | 356, 0, 176, 52 | PLAY: nazwa projektu (24), stan zapisu (16). Inne ekrany: sekcja i co czeka | FILES; z innych ekranów PLAY | – |
| T5 tryb zmiany | 532, 0, 88, 52 | BAR albo END (16) | przełącz | – |
| T6 metronom | 620, 0, 88, 52 | OFF, MIDI, HP, MIDI+HP (HP = gniazdo słuchawkowe płytki) (16) | wł./wył. | ustawienia |
| T7 urządzenia | 708, 0, 88, 52 | K, N, I, S: klawiatura, nanoKONTROL, MIDI IN, karta | DEVICES | – |
| N1 NOW | 4, 56, 352, 84 | nazwa (48), takt/długość (32), pasek 12 px z jednym polem na takt | – | – |
| N2 NEXT | 356, 56, 352, 84 | nazwa (48), ile miar do zmiany (48), numery taktów wejścia fillu i sekcji (16) | anuluj żądanie | – |
| N3 FILL | 708, 56, 88, 84 | FILL (24) | fill bieżącej sekcji i powrót do niej | – |
| Sekcja 1–8 | X(c), 142, 88, 64 | numer (16), nazwa (24 lub 16), F, długość (16) | żądanie sekcji | otwórz w SECTIONS |
| Bank sekcji | 708, 142, 88, 64 | zakres (16), 8 znaczników banków | następny niepusty bank | poprzedni |
| Partia 1–32 | X(c), 210 + 48·wiersz, 88, 48 | numer i nazwa (16), aktywność 8 px, pętla 4 px | mute | otwórz w PARTS |
| Bank partii ×4 | 708, 210 + 48·wiersz, 88, 48 | zakres (16), błękitna ramka = bank kontrolera | wybierz bank | – |
| Pasek kontrolera | 4, 406, 792, 24 | opis (16), komunikat (24) | – | – |
| Zakładki 1–6 | X(c), 432, 88, 48 | nazwa (16) | przejdź | – |
| UNDO, MENU, BACK | X(7–9), 432, 88, 48 | (16) | akcja | UNDO: ponów |

### 3.3 Zachowanie

- **Oczekiwanie.** Pole N2 świeci stale na bursztynowo (348×82 px, ok. 1/13 ekranu), a przycisk sekcji miga dwa razy na miarę. Licznik pokazuje miary do zmiany, powyżej 8 miar takty. Pod nazwą jest numer taktu wejścia w tej samej numeracji co T2, np. „FILL 1: bar 4 · Chorus: bar 5”. Ten sam numer podaje komunikat po żądaniu: „Chorus: enters at bar 5”.
- **Polimetria.** Dolny pasek każdej partii ma tyle odcinków, ile taktów ma jej pattern; zielony odcinek to takt, w którym partia jest teraz. Przy długościach powyżej 16 taktów pasek jest ciągły.
- **Fill.** Gra fill przypisany do sekcji docelowej. Przycisk z literą F ma fill. Filli nie ma w rzędzie sekcji; są na końcu listy w SECTIONS.
- **Mute** działa od razu. Przycisk pustej partii nie reaguje, pokazuje komunikat „Part 13 is empty”.
- **Metrum.** Liczba pól miar wynika z metrum: do 4 miar pola 14 px co 18 px, do 8 miar 8 px co 9 px, powyżej liczba zamiast pól.

### 3.4 Odświeżanie

| Co | Kiedy | Obszar |
| --- | --- | --- |
| Sekcja, oczekiwanie, mute, transport | przy zmianie, w najbliższym wygaszaniu | do 700×150 px |
| Pozycja, pola miar, licznik | co miarę | ok. 180×48 i 60×48 px |
| Paski pętli partii | co takt | 32 × 76×4 px |
| Aktywność MIDI | najwyżej 20 razy/s, tylko pola ze zmianą | 32 × 76×8 px |

Ekran rysuje zadanie o priorytecie niższym niż silnik MIDI i tylko czyta kopię stanu silnika. Przy dwóch buforach ramki zmieniony prostokąt trzeba narysować w obu (lista zmian z dwóch ostatnich ramek). Gdy brakuje czasu, pomija się aktywność MIDI, nigdy sekcje i transport. Przy 60 Hz jedna ramka to 17 ms, więc limit 50 ms zostawia zapas na jedną ramkę spóźnienia; czas rysowania pełnego ekranu trzeba zmierzyć na płytce.

## 4. Pozostałe ekrany

### 4.1 Wspólny układ ekranu edycji

| Element | x, y, w, h | Rola |
| --- | --- | --- |
| P1–P8 rząd parametrów | X(c), 56, 88, 52 | etykieta (16) i wartość (24/16); pokrętło `c` zmienia to pole |
| P9 kontekst | 708, 56, 88, 52 | bank partii, strona albo edytowany klip; dotyk = następny |
| Treść | 4, 112, 704, 292 | zawartość widoku |
| K1–K6 | 708, 112 + 48·(i−1), 88, 48 | wypełnione = widoki, obrysowane = akcje |

Zasada dotyku: **duże pole działa od razu, gęste pole najpierw wybiera.** Na siatce nut, liście i w macierzy pierwszy dotyk stawia kursor, drugi w tym samym miejscu wykonuje akcję. Dzięki temu wiersze 16–24 px nie są celami dotykowymi: celem jest cały obszar, a kursor trafia w najbliższą komórkę i można go poprawić strzałkami.

### 4.2 SECTIONS (aranżacja)

![SECTIONS](makiety/04-sekcje.svg)

- **Pokazuje:** kolumny = 8 partii banku, wiersze = 4 sekcje na stronę (x 4, y 140 + 52·wiersz, 88×52), nagłówki partii y 112, h 28. Nazwa sekcji jest w kolumnie 9.
- **Pole klipu:** długość w taktach i pasek szerokości sekcji podzielony na powtórzenia. Znak ≠ oznacza polimetrię: długość sekcji nie jest wielokrotnością długości patternu.
- **Akcje:** 1. dotyk wybiera, 2. otwiera PATTERN; na pustym polu tworzy pattern (domyślnie 4 takty). Przytrzymanie otwiera menu: nagraj, kopiuj, wklej, wyczyść. Wklejony klip jest kopią (FR-019).
- **Menu:** nowa sekcja, powiel, przesuń, usuń, nowy fill.
- **Pasek CHAIN** (y 348, 8 pól 88×56): kolejność utworu pod macierzą. Pole pokazuje numer kroku, sekcję, powtórzenia i takt początkowy; krok grany jest zielony, gdy gra chain.
  - 1. dotyk wybiera krok, a rząd P1–P8 pokazuje jego parametry jak w SONG / CHAIN; 2. dotyk skacze do kroku. Przytrzymanie: wstaw przed, przesuń, usuń.
  - Pierwsze puste pole za końcem ma znak + i dopisuje sekcję wybraną w macierzy.
  - Pole w kolumnie 9 przechodzi do następnych 8 kroków, przytrzymane otwiera SONG / CHAIN z widokiem 40 kroków. To ta sama lista, nie kopia.
  - MENU / „Hide chain” zwalnia miejsce na 5. wiersz sekcji.
- **Strony:** przesunięcie palcem w pionie albo PgUp/PgDn = 4 sekcje, w poziomie = bank partii.

**Warstwa SECTION** (wszystkie partie jednej sekcji)

![SECTION](makiety/20-sekcja.svg)

- **Wejście:** drugi dotyk nazwy sekcji w kolumnie 9 albo Enter. BACK wraca do macierzy, P9 przechodzi do następnej sekcji.
- **Pokazuje:** 32 partie w siatce 8×4 jak na PLAY (pola 88×60, y 112 + 60·wiersz). W polu: długość, liczba powtórzeń albo ≠ i pasek podziału sekcji.
- **Akcje:** 1. dotyk wybiera partię, 2. otwiera PATTERN; na pustym polu tworzy pattern. Na dole (y 352, pola 176×52) START, DUPLICATE, CLEAR, DELETE; trzy ostatnie można cofnąć. START to zwykłe żądanie sekcji, a przy zatrzymanym utworze także start.

### 4.3 PATTERN

**ROLL** (melodia, akordy, kontrolery)

![ROLL](makiety/05-pattern-roll.svg)

- Siatka x 64, y 132: 16 kolumn po 40 px, 12 wierszy po 16 px. Klawiatura x 4, w 60. Pasmo y 328, h 76: dynamika, pitch bend albo CC (przycisk LANE).
- VIEW: ½, 1, 2 lub 4 takty. Przy 4 taktach kolumna to 1/4 nuty. Siatka 1/32 wymaga widoku ½ taktu, triole mają 12 kolumn po 53 px i 4 px zapasu.
- 2. dotyk kursora wstawia nutę o wartości z P3 i P4, na istniejącej nucie ją usuwa. Przeciągnięcie w paśmie ustawia wartości.

**STEPS** (perkusja, rytm jednego głosu)

![STEPS](makiety/06-pattern-siatka.svg)

- 16 pól 88×60 (y 112 i 172); jedno dotknięcie wstawia lub usuwa krok. Suwaki 1–8 ustawiają dynamikę kroków w wierszu z kursorem.
- Poniżej podgląd 10 głosów (y 234, wiersze 17 px, kroki co 38 px). Głos (DRUM) zmienia P1 albo ↑↓.
- Domyślna dla partii na kanale 10; dla pozostałych domyślny jest ROLL.

**LIST** (wszystkie zdarzenia, dokładne wartości)

![LIST](makiety/07-pattern-lista.svg)

- 11 wierszy po 24 px od y 136; kolumny tekstu x: 8, 132, 240, 356, 444, 532. FILTER ukrywa typy zdarzeń. SysEx otwiera edytor bajtów na warstwie KEYBOARD (HEX).

**Wspólne dla ROLL, STEPS i LIST:** ten sam kursor, zaznaczenie, QUANTIZE i GRID. Zmiana widoku zostawia kursor na tym samym zdarzeniu. QUANTIZE działa przy odtwarzaniu i nie zmienia nut; na stałe zapisuje ją dopiero job.

**JOB i RECORD** (układ z 4.1):

| Widok | P1–P8 | Treść |
| --- | --- | --- |
| JOB | JOB, FROM, TO, PARTS, DRUMS, VALUE, STRENGTH, TARGET | kafle 176×48 w 4 kolumnach: QUANTIZE, HUMANIZE, TRANSPOSE, VELOCITY, GATE TIME, COPY, INSERT, DELETE, SHIFT, CLEAR, CRESCENDO, EXTRACT; na dole EXECUTE (x 356, y 352, 352×52) |
| RECORD | MODE, COUNT-IN, IN QUANT., FROM, TO, STEP, VELOCITY, CLICK | zostaje ostatni widok nut; nowe nuty pojawiają się co miarę |

RECORD uzbraja nagrywanie (T1 miga na czerwono), start zaczyna po przedtakcie. W trybie Step nuta z klawiatury MIDI zapisuje krok i przesuwa kursor o STEP, Spacja nadal oznacza start/stop, a pauzę wstawia →.

### 4.4 SONG

![CHAIN](makiety/08-song-chain.svg)

- **CHAIN:** 40 kroków na stronie (8×5, pola 88×58 od y 112): sekcja, powtórzenia, takt początkowy. START uruchamia chain od wybranego kroku. Żądanie sekcji w trakcie chain wstrzymuje go; START wznawia.

![CONTROL](makiety/09-song-tory.svg)

- **CONTROL:** pięć torów po 52 px od y 140, oś czasu x 92, 19 px na takt przy widoku 32 taktów. Wywołanie INIT ma podaną partię i pozycję.
- **TRACKS (Track View):** ten sam układ osi czasu, zamiast torów 8 partii po 33 px (podgląd, wybór kursorem). Zaznaczony zakres taktów przechodzi do JOB.

![CHORDS](makiety/10-song-akordy.svg)

- **CHORDS:** 8 taktów paska (y 112, h 48), 12 rdzeni, 3 skróty basu, brak akordu i 16 typów (pola 88×60 od y 164). Inny bas ustawia P5. PARTS wskazuje, które partie idą za akordem. Dźwięk B oznacza polskie H, jak w instrumentach.

### 4.5 PARTS

![PARTS](makiety/11-partie.svg)

- **PARTS:** 8 pól 176×72 i lista INIT wybranej partii. SEND to jedyny ręczny sposób wysłania; wybór INIT niczego nie wysyła, zgodnie z regułą „nigdy sama”.

![MIXER](makiety/12-mikser.svg)

- **MIXER:** kolumny 88×232, tor suwaka 160 px, obok poziom MIDI. Błękitny trójkąt pokazuje, gdzie stoi fizyczny suwak, który trzeba „złapać” (rozdział 5). Przycisk PAN zmienia parametr pokręteł: PAN, REVERB, CHORUS, EXPRESSION, dowolne CC. RESET przywraca domyślne, z cofnięciem.

![INIT](makiety/13-init.svg)

- **INIT:** biblioteka (x 4, w 264) i kroki (x 268, w 440), wiersze 48 px. Typy kroku: Bank, Program, CC, SysEx, Wait. Import i eksport JSON są w MENU i w FILES.
- **PLAY FX:** układ MIXER; przycisk akcji wybiera parametr: transpozycja, przesunięcie w czasie, dynamika, długość nut, swing, humanizacja.

### 4.6 SYSTEM

![METRONOME](makiety/14-metronom.svg)

- **METRONOME:** trzy rzędy parametrów (y 56, 136, 216). Pokrętła sterują tym rzędem, w którym jest fokus. MODE: always, rec only. COUNT-IN: 0, 1, 2 takty. BEAT: as meter, 1/8, 1/4, 1/2. Próby grają dźwięk bez uruchamiania utworu.

![FILES](makiety/15-pliki.svg)

- **FILES:** 6 plików na stronę (528×48) i 9 akcji (88×56). TYPE: project, MIDI, INIT. Import SMF pyta, czy utworzyć nowy projekt, czy dodać ścieżki do sekcji, i pokazuje przypisanie kanałów do partii.

![MAPPING](makiety/16-sterowanie.svg)

- **MAPPING:** górny rząd ustawia zmianę sekcji przez MIDI (rozdział 9.1), pod nim lista funkcji z LEARN.

![MIDI/SYNC](makiety/21-sync.svg)

- **MIDI/SYNC:** pole stanu (y 112, h 72, napis 32 px) i filtry: 7 typów komunikatów × MIDI IN, OUT-A, OUT-B (pola 88×64 od y 208). SOURCE: Internal, Clock, MTC. ON LOSS: stop albo keep playing, czyli graj dalej w ostatnim tempie. Stany pola: INTERNAL (szary), WAITING FOR CLOCK (bursztynowy), LOCKED z tempem (zielony), CLOCK LOST (czerwony).
- Przy zegarze zewnętrznym start/stop przychodzi z zewnątrz. Dotknięcie T1 w stanie WAIT anuluje czekanie.

![DEVICES](makiety/22-urzadzenia.svg)

- **DEVICES:** po lewej cztery urządzenia (352×56), po prawej aktywność 16 kanałów OUT-A i OUT-B (pola 44×44, bez dotyku), na dole 4 ostatnie zdarzenia i licznik zgubionych bajtów MIDI z RESET. Lista odświeża się najwyżej 10 razy/s i pomija Clock, żeby nie zabierać czasu silnikowi. Przepełnienie zapala też czerwoną diodę.

| Widok | P1–P8 | Treść |
| --- | --- | --- |
| DISPLAY | BRIGHTNESS, STAGE, MESSAGE, BLINK, TOUCH | test dotyku; STAGE = większy kontrast i blokada SYSTEM w czasie grania |

## 5. Model interakcji

**Wybór i fokus.** Zawsze jest jeden błękitny fokus. Wybrany obiekt (sekcja, klip, nuta, krok) wypełnia rząd P1–P8 swoimi parametrami.

**Aktywny parametr.** Jedno pole w rzędzie jest aktywne (błękitne tło). Na PLAY aktywne jest tempo. Zmiana działa tak samo wszędzie:

| Źródło | Wybór parametru | Zmiana wartości |
| --- | --- | --- |
| Dotyk | dotknij pola | przeciągnij w pionie (8 px = 1 krok) albo dotknij drugi raz: warstwa VALUE |
| Klawiatura | `[` i `]` | `+` / `−`; Shift ×10, Ctrl = krok najmniejszy; Enter i wpisanie liczby |
| Pokrętła 1–8 | obrót od razu aktywuje pole | obrót |
| Pasek 9 (1. gen.) | – | pokrętło ± STEP, suwak cały zakres |

**Pokrętła i suwaki wysyłają pozycję, nie ruch,** dlatego:

- parametry 0–127 (głośność, pan, CC, dynamika) używają przechwycenia: wartość rusza się dopiero, gdy suwak minie jej obecne położenie;
- pozostałe liczby i listy zmienia różnica pozycji od chwili aktywacji pola; przy liście 4 działki pokrętła to 1 pozycja;
- suwak 9 nie rusza tempa w czasie grania, żeby przypadkowe dotknięcie nie zepsuło utworu. Działa wtedy pokrętło 9.

**Warstwa VALUE.** Zakres i stara wartość są widoczne. W czasie grania tempo zmienia się po OK; kroki ±1 i ±10 oraz TAP działają od razu.

![VALUE](makiety/17-wartosc.svg)

**Klawiatura ekranowa.** Otwiera się dla nazw, gdy nie ma klawiatury USB, albo po drugim dotknięciu pola. Klawisze 80×58 px.

![KEYBOARD](makiety/18-klawiatura.svg)

**Wstecz.** Zamyka warstwę bez zapisania wartości; bez warstwy przechodzi do PLAY. Na PLAY nic nie robi.

**Menu.** Warstwa z listą do 12 poleceń: 2 kolumny pól 352×58 od x 4 i 356, y 56. Zawiera polecenia bieżącego widoku; ostatnie pole to zawsze PANIC. Na PLAY: zapisz, otwórz, nowa sekcja, odcisz wszystko, PANIC.

**Cofnij.** 32 kroki, wspólne dla całego projektu; komunikat mówi, co cofnięto („Undo: delete section Bridge”).

- Obejmuje: nuty i zdarzenia, joby, nagranie (jedno przejście = jeden krok), klipy, sekcje, chain, tory, partie, INIT.
- Nie obejmuje: transportu, żądań sekcji, mute, tempa zmienianego na żywo, wysłanych komunikatów MIDI, plików.
- Kolejne obroty tego samego parametru w ciągu 1 s to jeden krok.

**Potwierdzenia** są tylko tam, gdzie UNDO nie pomoże: usunięcie i nadpisanie pliku, otwarcie projektu przy niezapisanych zmianach. Zapis tworzy kopię `.bak` poprzedniej wersji.

![CONFIRM](makiety/19-potwierdzenie.svg)

**Komunikaty.** Każda akcja z klawiatury lub kontrolera daje komunikat 24 px w pasku y 406 na 2 s; nowy zastępuje poprzedni. Wzór: „obiekt: nowy stan”, np. „Mute: 4 Guitar”, „Switch: at section end”, „REC: select a part”. Klawisz bez funkcji nie daje komunikatu.

![Komunikat](makiety/02-play-komunikat.svg)

## 6. Mapy sterowania

### 6.1 Klawiatura USB

**Wszędzie** (poza wpisywaniem tekstu i liczb):

| Klawisz | Funkcja | Dziś |
| --- | --- | --- |
| Spacja | start/stop | bez zmian |
| F1–F8 | sekcja 1–8 w banku | było F1–F12 |
| F9 / F10 | poprzedni / następny bank sekcji | zmiana |
| F11 | fill bieżącej sekcji | zmiana |
| F12 | PLAY | zmiana |
| 1–8 | mute partii 1–8 w banku | było 1–9, 0 |
| 9 / 0 | poprzedni / następny bank partii | zmiana |
| T, K, L | tryb zmiany, metronom, wyjścia metronomu | bez zmian |
| R | uzbrój / rozbrój nagrywanie | nowe |
| + / − | aktywny parametr; Shift ×10, Ctrl dokładnie | rozszerzone |
| Ctrl+1–6 | zakładki | nowe |
| Esc | wstecz | **było stop** |
| M | menu | nowe |
| Ctrl+Z / Ctrl+Y, Ctrl+S | cofnij / ponów, zapisz | nowe |
| Ctrl+Spacja | PANIC (wszystkie nuty off) | nowe |

Układ powtarza nanoKONTROL: rząd F = górne przyciski, rząd cyfr = dolne, 9. i 10. klawisz = banki. Esc nie zatrzymuje już grania, bo przy wychodzeniu z edycji łatwo nacisnąć go o raz za dużo.

**Zależnie od ekranu:**

| Klawisz | PLAY | Ekrany edycji |
| --- | --- | --- |
| ← → | poprzednia / następna sekcja | kursor |
| ↑ ↓ | tempo ±1 (Shift ±10) | kursor; w STEPS zmiana głosu |
| Tab / Shift+Tab | – | następny / poprzedni widok zakładki |
| `[` `]` | – | poprzedni / następny parametr |
| Enter | – | jak drugi dotyk: otwórz, wstaw, wpisz wartość |
| Insert / Delete | Delete = anuluj żądanie | wstaw / usuń |
| Shift + strzałki, Ctrl+C/X/V | – | zaznacz, kopiuj, wytnij, wklej |
| PgUp / PgDn, Home / End | bank partii | strona, początek / koniec |

### 6.2 nanoKONTROL (1. generacja)

| Element | Wszystkie ekrany |
| --- | --- |
| Górne 1–8 / górny 9 | sekcje 1–8 w banku / następny bank sekcji |
| Dolne 1–8 / dolny 9 | mute 1–8 w banku / następny bank partii |
| REW / FF | poprzednia / następna sekcja; przy zatrzymaniu w PATTERN i SONG: takt wstecz / naprzód |
| PLAY / STOP | start / stop; STOP przy zatrzymanym: początek i wszystkie nuty off |
| LOOP | tryb zmiany sekcji (przy puszczeniu); przytrzymany 0,6 s: metronom wł./wył. |
| REC | uzbrój nagrywanie; w czasie grania w PATTERN: punch in/out |
| SCENE | bez znaczenia: sceny 2–4 mają tę samą mapę co scena 1 |

| Kontekst | Pokrętła 1–8 | Suwaki 1–8 | Pasek 9 |
| --- | --- | --- | --- |
| PLAY | pan partii banku | głośność partii banku | tempo |
| MIXER, PLAY FX | wybrany parametr partii | głośność | aktywny parametr |
| PATTERN ROLL, STEPS | rząd parametrów | dynamika 8 kroków od kursora | aktywny parametr |
| Pozostałe | rząd parametrów z fokusem | głośność | aktywny parametr |

### 6.3 nanoKONTROL2

Paski 1–8 działają jak w 1. generacji. Różnice:

| Element | Funkcja |
| --- | --- |
| S 1–8 / M 1–8 | sekcje / mute |
| R 1–8 | wybierz partię (do edycji i nagrywania) |
| TRACK ◀ ▶ | bank partii |
| MARKER ◀ ▶ | bank sekcji |
| MARKER SET | metronom wł./wył. (przy puszczeniu) |
| SET + pokrętło 8 | aktywny parametr; na PLAY tempo (zastępuje pasek 9) |
| CYCLE | tryb zmiany sekcji |
| REW, FF, PLAY, STOP, REC | jak w 1. generacji |

### 6.4 Dotyk, płytka

| Gest | Znaczenie |
| --- | --- |
| dotknięcie | akcja (duże pole) albo wybór (gęste pole); reaguje przy przyłożeniu palca dla transportu, sekcji i mute, przy puszczeniu dla reszty |
| drugi dotyk w to samo miejsce | otwórz / wstaw / wpisz |
| przytrzymanie 0,6 s | menu obiektu albo funkcja dodatkowa; na polach sekcji i partii na PLAY tylko przy zatrzymanym utworze |
| przeciągnięcie w pionie na wartości | zmiana wartości |
| przesunięcie w treści | strona lub bank, przeskok bez animacji |
| dwa palce | kilka mute naraz |

Powód wyjątku: w czasie grania te pola działają już przy przyłożeniu palca, więc przytrzymanie wysłałoby też żądanie albo mute.

USER: start/stop.

| Dioda | Znaczenie |
| --- | --- |
| zielona | gra |
| pomarańczowa | każda miara |
| niebieska | każdy takt; szybko miga = sekcja czeka; świeci stale = fill |
| czerwona | świeci = nagrywanie; szybko miga 2 s = przepełnienie bufora MIDI lub błąd |

## 7. Stany i informacja zwrotna

![Stany](makiety/03-stany.svg)

| Stan | T1 i pole NOW | Pole NEXT | Diody | Dźwięk |
| --- | --- | --- | --- | --- |
| Zatrzymany | STOP szare, nazwa przygaszona, pasek pusty | podpowiedź | – | – |
| Gra | PLAY zielone, pasek taktów | pusta ramka; w chain następny krok szarym tekstem | zielona, pomarańczowa, niebieska | metronom |
| Sekcja oczekuje | bez zmian | bursztynowe, nazwa i licznik; przycisk sekcji miga | niebieska szybko miga | – |
| Fill | nazwa fillu i pasek fioletowe | bursztynowe, sekcja docelowa | niebieska stale | – |
| Nagrywanie | REC czerwone, pasek czerwony | tryb, partia, kwantyzacja; oczekująca sekcja ma pierwszeństwo | czerwona stale | przedtakt z akcentem |
| Uzbrojone | T1 miga na czerwono | „ready to record” | – | – |
| Brak urządzenia | bez zmian | komunikat 5 s, potem pusta litera w T7 | – | – |
| Błąd (brak karty, zapis) | bez zmian | czerwona ramka do dotknięcia; granie trwa | czerwona szybko miga | – |
| Czeka na zegar zewnętrzny | T1 „WAIT” bursztynowe, w T3 EXT i tempo „---.--” | „WAITING FOR CLOCK” | niebieska miga co 0,5 s | – |
| Zegar utracony w czasie grania | T3: EXT na czerwono | czerwona ramka „CLOCK LOST” i co się dzieje: stop albo dalej w ostatnim tempie | czerwona szybko miga | – |
| Puste miejsce | ciemna ramka z numerem | – | – | – |

Gdy stany się nakładają, pole NEXT pokazuje w kolejności: sekcja oczekująca, błąd, nagrywanie, urządzenie. Po odłączeniu nanoKONTROL pasek y 406 pokazuje klawisze zamiast pokręteł, a bez klawiatury krótką podpowiedź dotykową.

## 8. Fazowanie

| Etap | Zakres | Co daje | Wymaga w firmware |
| --- | --- | --- | --- |
| **1. Granie** | 1a: czcionki, belka górna, PLAY, komunikaty, nowa mapa klawiszy i banki nanoKONTROL. 1b: dotyk na tych samych strefach | znika problem 1, 3, 5 i 6 z briefu; widać 32 partie | nazwy sekcji i partii, anulowanie żądania, fill na żądanie, odczyt miar do zmiany, sterownik GT911 |
| **2. Konfiguracja** | PARTS, MIXER, INIT, SECTIONS (bez edycji nut), METRONOME, MAPPING, DEVICES, FILES, warstwy, cofanie, MIDI/SYNC (master i filtry) | koniec ustawień w kodzie; własne projekty | karta SD, format projektu, INIT, learn, MIDI IN |
| **3. Pattern** | STEPS, ROLL, LIST, RECORD, JOB, PLAY FX | nagrywanie i edycja bez komputera | zapis zdarzeń w czasie grania, edycja klipów przy grającym silniku |
| **4. Utwór** | CHAIN (też pasek w SECTIONS), CONTROL, TRACKS, CHORDS, SMF, synchronizacja slave i MTC | kompletne utwory | Song Mode, ścieżki sterujące, model akordów |

**Etap jest skończony, gdy:**

| Etap | Kryteria |
| --- | --- |
| 1 | start/stop, sekcja i mute działają jedną akcją z dotyku, klawiatury i nanoKONTROL; z 80 cm da się odczytać sekcję graną, oczekującą i licznik; zmiana stanu jest na ekranie w ≤50 ms; przy ciągłym rysowaniu zegar MIDI nie ma większego rozrzutu niż z wyłączonym ekranem, a licznik przepełnień stoi na 0; odłączenie USB w czasie grania niczego nie zatrzymuje |
| 2 | projekt zapisany i otwarty po restarcie ma te same sekcje, partie, długości, INIT i mapę kontrolera; każdą liczbę da się zmienić dotykiem, z klawiatury i pokrętłem; UNDO przywraca usuniętą sekcję; wyjęcie karty podczas zapisu nie niszczy poprzedniej wersji pliku |
| 3 | pattern da się nagrać, skwantyzować i poprawić bez komputera; ta sama nuta ma tę samą pozycję, długość i dynamikę w ROLL, STEPS i LIST; każdy job i każde nagranie cofa jeden krok; edycja w czasie grania nie zostawia wiszących nut |
| 4 | utwór z chain, zmianami tempa i akordami gra od początku do końca bez dotykania; zaimportowany SMF 0 i SMF 1 gra jak oryginał; w trybie slave start następuje dopiero po sygnale zegara, a jego zanik działa zgodnie z ON LOSS |

**Etap 1 w szczegółach.** Używa tylko tego, co silnik już robi: sekcje, fill, tryb zmiany, mute, tempo, metronom i monitor kanałów. Pasek kontrolera pokazuje wtedy „upper: SECTIONS | lower: MUTE | knob 9: TEMPO”, bo głośności i panoramy jeszcze nie ma. Zakładki 2–6 są przygaszone i dają komunikat „Coming soon”. Kolejność prac: czcionka 16 i 24, belka, sekcje, partie, pole NOW/NEXT, komunikaty, potem dotyk.

W etapie 1 aktywność partii można liczyć z monitora kanałów (port i kanał partii). Dwie partie na tym samym kanale pokażą wtedy to samo.

Do etapu 4 miejsce paska CHAIN w SECTIONS zajmuje piąty wiersz sekcji.

## 9. Założenia i pytania

### 9.1 Odpowiedzi na pytania otwarte z briefu

1. **32 partie i 64 sekcje.** Partie: na PLAY wszystkie naraz w siatce 8×4, na pozostałych ekranach banki po 8. Sekcje: 8 banków po 8, bo utwór rzadko ma ich więcej niż 8–12, a puste banki są pomijane. Zoom odrzucam: wymaga gestów i skalowania tekstu.
2. **Siatka czy piano roll.** Oba. STEPS dla perkusji (duże pola, jedno dotknięcie), ROLL dla melodii i kontrolerów, LIST dla dokładnych wartości i SysEx. Wspólny kursor.
3. **9 pasków na 32 partie.** Paski 1–8 = bank partii, dolny przycisk 9 = następny bank, pasek 9 = aktywny parametr. Osiem, a nie dziewięć, bo 32 dzieli się równo i tak samo działa nanoKONTROL2.
4. **SCENE.** Nie używać jako przełącznika trybów. Zgodnie z briefem sceny są w samym kontrolerze, więc sekwencer pozna scenę dopiero po ruchu kontrolki i do tego czasu ekran pokazywałby nieprawdę. Wszystkie cztery sceny dostają tę samą mapę, więc przypadkowe naciśnięcie nie szkodzi. W MAPPING można włączyć „Scene = part bank”.
5. **Własny panel.** Minimum: jeden enkoder z przyciskiem i trzy klawisze: START/STOP, FILL, BACK. Enkoder zmienia aktywny parametr, a naciśnięty działa jak Enter; kręci się bez końca, więc nie potrzebuje przechwytywania. Rozszerzenie: 8 klawiszy pod ekranem co 12 mm, czyli dokładnie w osiach kolumn (88 px = 12,0 mm), działających jak F1–F8.
6. **Polimetria i fill.** Polimetria: pasek pętli pod każdą partią na PLAY, w SECTIONS podział na powtórzenia i znak ≠. Fill: fioletowe pole NOW z równocześnie widoczną bursztynową sekcją docelową.
7. **Zmiana sekcji przez MIDI.** MAPPING, górny rząd: TYPE (Program, Note, CC), INPUT, CHANNEL, FROM NO., COUNT, FILL. Sekcja = numer − FROM NO. + 1; dla CC liczy się wartość kontrolera o wybranym numerze. Domyślnie Program Change na kanale 16, bo nie koliduje z graniem. Przy nucie wybrany zakres klawiszy nie jest nagrywany. LEARN ustawia typ, kanał i numer jednym komunikatem.

### 9.2 Założenia

- Przyciski nanoKONTROL są w trybie chwilowym (wysyłają też puszczenie), bo tego wymaga przytrzymanie LOOP. W trybie przełączanym metronom zostaje na ekranie i klawiszu K.
- nanoKONTROL nie wysyła nic przy samej zmianie sceny. Warto sprawdzić w monitorze MIDI; jeśli wysyła, sceny jako banki partii stają się dobrym wyborem domyślnym.
- Fille zajmują miejsce w limicie 64 sekcji, ale nie mają numeru na PLAY.
- Głośność i pan partii to CC 7 i CC 10 wysyłane przez SeqH7; INIT może je nadpisać i wtedy ekran pokazuje wartość z INIT.
- Mute wycisza nuty od razu i wysyła note off; CC i Program Change wyciszonej partii nadal idą.
- Kwantyzacja przy odtwarzaniu, swing i 32 kroki cofania to propozycje spoza briefu.
- Regułę „fill należy do sekcji docelowej” potwierdziłem w `core/src/seq_engine.c`. Poza tym projekt opiera się na briefie i obrazkach.

### 9.3 Pytania, które zmieniłyby projekt

1. Czy Esc = stop jest odruchem, którego nie chcesz tracić? Jeśli tak, Esc może zatrzymywać na PLAY, a wracać na pozostałych ekranach.
2. Czy na żywo częściej regulujesz głośność partii z SeqH7, czy z modułu? Jeśli z modułu, suwaki na PLAY mogą sterować czymś innym.
3. Ile partii i sekcji ma typowy utwór? Przy stałej liczbie do 16 partii PLAY mógłby mieć pola dwa razy wyższe.
4. Czy sekcja w trybie END ma mieć skrót „teraz, na najbliższym takcie”? Najprościej: drugie naciśnięcie tej samej oczekującej sekcji.
5. Czy akordy mają być rozpoznawane z klawiatury na żywo, jak w aranżerze? Wtedy PLAY potrzebuje stałego pola akordu, najpewniej w miejscu T4.

### 9.4 Pokrycie wymagań UX

| Wymaganie | Gdzie |
| --- | --- |
| UX-01, 02, 03 | 3.2, 3.3, 6.1–6.2; mute, sekcja i start działają na każdym ekranie; dotykiem sekcje i mute na PLAY |
| UX-04, 05, 07 | 1, 2, 5; parametry metronomu, pliki i edycja klipu w 2 krokach od PLAY |
| UX-06 | 2 |
| UX-08 | 3, 4.2 (macierz i warstwa SECTION), 9.1 |
| UX-09, 10, 11 | 5 |
| UX-12 | 4.3 |
| UX-13, 14, 15 | 6, 4.6 |
| UX-16, 17, 18 | 3.1, 5, 3.2 (T7) |
