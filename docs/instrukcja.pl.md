# SeqH7 – instrukcja użytkownika

Wersja programu: 1.0.0-beta.12 · [English version](manual.en.md)

![Ekran startowy](img/start.png)

SeqH7 to sekwencer MIDI z ekranem dotykowym. Nagrywasz krótkie patterny, składasz z nich sekcje (zwrotka, refren, fill),
a sekcje w cały utwór. Możesz też grać na żywo jak na aranżerze: przełączać sekcje, sterować akordami lewą ręką
i grać prawą na kilku brzmieniach naraz. SeqH7 sam nie wydaje dźwięków (poza metronomem), tylko steruje syntezatorami.

Napisy na ekranie są po angielsku. W tekście są **WYRÓŻNIONE** tak, jak wyglądają na ekranie.

## Spis treści

1. [Podłączenie](#1-podłączenie)
2. [Pierwsze 10 minut](#2-pierwsze-10-minut)
3. [Jak zbudowany jest utwór](#3-jak-zbudowany-jest-utwór)
4. [Obsługa ekranu](#4-obsługa-ekranu)
5. [PLAY: granie na żywo](#5-play-granie-na-żywo)
6. [Prawa ręka i One Touch](#6-prawa-ręka-i-one-touch)
7. [SECTIONS: sekcje](#7-sections-sekcje)
8. [PATTERN: nagrywanie i edycja nut](#8-pattern-nagrywanie-i-edycja-nut)
9. [PARTS: partie, mikser i brzmienia](#9-parts-partie-mikser-i-brzmienia)
10. [Akordy i harmonia](#10-akordy-i-harmonia)
11. [SONG: cały utwór](#11-song-cały-utwór)
12. [Projekty i karta SD](#12-projekty-i-karta-sd)
13. [Import plików MIDI i stylów Yamahy](#13-import-plików-midi-i-stylów-yamahy)
14. [Syntezatory: DEVICES](#14-syntezatory-devices)
15. [Kontrolery i MIDI learn](#15-kontrolery-i-midi-learn)
16. [Klawiatura komputerowa](#16-klawiatura-komputerowa)
17. [Enkoder](#17-enkoder)
18. [Gdy coś nie działa](#18-gdy-coś-nie-działa)
19. [Ograniczenia](#19-ograniczenia)

---

## 1. Podłączenie

| Gniazdo | Do czego |
|---|---|
| **MIDI OUT** (DIN, na nakładce) | syntezator; na ekranie to wyjście **OUT-A** |
| **MIDI IN** (DIN, na nakładce) | klawiatura MIDI |
| **CN18** (USB-C) | klawiatury i syntezatory USB-MIDI, kontroler, klawiatura komputerowa; kilka naraz przez hub |
| **słuchawki** | metronom |
| **microSD** | projekty, pliki do importu, listy brzmień (FAT32 lub exFAT) |

- Przez USB można podłączyć naraz do 8 urządzeń MIDI.
- Kilka syntezatorów zasilanych z USB bierze za dużo prądu: użyj huba **z własnym zasilaczem**.
- Do huba z wtykiem USB-A potrzebna jest przejściówka USB-C (wtyk) → USB-A (gniazdo).
- Urządzenia można podłączać i odłączać podczas grania. Odłączenie niczego nie zatrzymuje.

Litery w prawym górnym rogu pokazują, co działa (wypełnione = jest):
**K** klawiatura komputerowa, **N** nanoKONTROL, **I** wejście MIDI, **S** karta SD (czerwone = nie da się jej odczytać).

## 2. Pierwsze 10 minut

**Sprawdź, czy syntezator gra**

1. Podłącz syntezator do MIDI OUT, ustaw go na kanał 1 i włącz SeqH7.
2. Z kartą otwiera się ostatni projekt, bez niej wbudowane demo. Naciśnij **PLAY** w lewym górnym rogu.

**Nagraj pierwszy pattern**

1. **MENU → New empty project**. Powstaje jedna sekcja 4 takty i 8 partii.
2. **PARTS**: dotknij partii. W **OUTPUT** wybierz syntezator, a w **CHANNEL** kanał, którego on słucha (przytrzymaj pole, żeby zobaczyć listę).
3. **PATTERN**: zagraj coś na klawiaturze MIDI. Powinno być słychać wybraną partię.
4. **REC**, potem **PLAY**. Po odliczeniu graj; pattern powtarza się w kółko, więc możesz dogrywać.
5. **REC** kończy nagrywanie, a muzyka gra dalej. **UNDO** cofa całe nagranie.
6. **SYSTEM → SAVE AS…**, wpisz nazwę, **OK**.

**Zbuduj z tego utwór**

1. **SECTIONS → MENU → New section** dodaje następną sekcję. „Duplicate section” robi kopię, którą można zmienić.
2. Pod tabelą dotykaj **+ CHAIN**, żeby dopisywać wybrane sekcje w kolejności.
3. **SONG → PLAY** gra całość.

## 3. Jak zbudowany jest utwór

- **Partia** – jeden instrument: wyjście, kanał MIDI, brzmienie, głośność. Do 32, wspólne dla całego utworu.
- **Pattern** – nuty jednej partii w jednej sekcji, 1–64 takty. Krótszy od sekcji powtarza się w niej.
- **Sekcja** – wszystkie patterny grające razem, np. zwrotka. Ma długość 1–64 takty.
- **Fill** – krótkie przejście, które gra przed wejściem do sekcji.
- **Chain** – kolejność sekcji w utworze, do 128 kroków.
- **Projekt** – to wszystko razem, jeden plik na karcie.

## 4. Obsługa ekranu

![Menu](img/menu.png)

Na dole są zakładki **PLAY, SECTIONS, PATTERN, SONG, PARTS, SYSTEM** oraz **UNDO**, **MENU** i **BACK**.
Prawa kolumna wybiera widok w zakładce.

| Gest | Co robi |
|---|---|
| dotknięcie | wybiera albo włącza |
| drugie dotknięcie tego samego | otwiera |
| przytrzymanie (0,6 s) | menu albo lista wartości |
| przeciąganie pola u góry | zmienia wartość |
| przesunięcie palcem po liście lub tabeli | następna strona albo następne partie |

- **UNDO** cofa 32 ostatnie zmiany utworu; przytrzymane ponawia. Nie dotyczy MUTE, tempa z górnej belki, prawej ręki, plików ani DEVICES.
- **BACK** wraca do ekranu, z którego przyszedłeś, a na końcu do PLAY. Nigdy nie zatrzymuje grania.
- **MENU → PANIC** ucisza wszystko, gdy nuta zawiśnie.
- Prawie wszystko można zmieniać podczas grania.

**Kolory:** błękitny = wybrane, biały = włączone, zielony = gra, bursztynowy = czeka, fioletowy = fill,
czerwony = nagrywanie, usuwanie albo błąd.

**Wpisywanie nazw:** dotknij pola **NAME**. Litery wybierasz na ekranie, enkoderem albo z klawiatury. **OK** zatwierdza, **CANCEL** zostawia starą nazwę.

![Wpisywanie nazwy](img/typing.png)

## 5. PLAY: granie na żywo

![Ekran PLAY](img/play.png)

Górna belka jest na każdym ekranie: **PLAY/STOP**, pozycja (takt.miara), tempo, nazwa, **SWITCH** i **CLICK**.

- **Sekcja:** dotknij jej, a wejdzie w najbliższym miejscu zmiany. Bursztynowe pole mówi, co przyjdzie i za ile. Dotknięcie tego pola anuluje.
- **SWITCH:** **BAR** = zmiana na najbliższym takcie, **END** = na końcu sekcji.
- **FILL** gra fill bieżącej sekcji. Litera **F** oznacza sekcję, która go ma.
- **Partia:** dotknięcie wycisza ją (**MUTE**) i włącza z powrotem. Kilka palców działa naraz.
- **Tempo:** przeciągaj pole tempa w górę lub w dół albo dotknij go i kręć enkoderem.
- **MIXER** w prawym dolnym rogu otwiera mikser, a **BACK** w tym samym miejscu wraca do PLAY.
- **CLICK** włącza metronom; przytrzymanie zmienia, gdzie gra: MIDI i słuchawki, tylko MIDI, tylko słuchawki.
  Syntezator i dźwięk wybierasz w **SYSTEM → METRONOME** ([rozdział 8](#metronom-i-odliczanie)).
- Widać 16 sekcji i 16 partii. Dotknij błękitnego pola po prawej (**SECTIONS 1–8**, **1–8**), żeby zobaczyć następne.

Przy zatrzymanym utworze przytrzymanie sekcji lub partii otwiera ją do edycji.

## 6. Prawa ręka i One Touch

![Prawa ręka na PLAY](img/right-hand-play.png)

Klawiatura może grać na czterech partiach naraz: **R1–R4** na dole ekranu PLAY.

- Dotknij **+ part** i wybierz partię. Potem dotknięcie włącza ją (biała) i wyłącza.
- Przytrzymanie wybiera inną partię.
- Dopóki nie wybierzesz żadnej, klawiatura gra na partii wybranej do edycji.
- Na PATTERN, PARTS i INIT klawiatura gra tylko partię, którą tam edytujesz.

![Ekran prawej ręki](img/right-hand.png)

**RIGHT HAND** otwiera ustawienia:

- **OCTAVE** – przesunięcie o −3 do +3 oktaw.
- **LOW KEY, HIGH KEY** – zakres klawiszy, np. bas do B3, fortepian od C4. Gdy pole miga, naciśnij klawisz na klawiaturze i to on zostanie granicą.

**One Touch (OTS 1–4)** pamięta cały układ prawej ręki: partie, ich włączenie, oktawy i zakresy.

- Przytrzymaj pusty OTS, żeby zapisać obecny układ. Dotknij, żeby go przywołać, także podczas grania.
- **OTS LINK** na ekranie prawej ręki przywołuje zestaw razem z sekcją: Main A → OTS 1, Main B → OTS 2 itd.

## 7. SECTIONS: sekcje

![Ekran SECTIONS](img/sections.png)

Wiersz to sekcja, kolumna to partia, pole to pattern. Znak **≠** znaczy, że pattern nie mieści się w sekcji całą liczbę razy.

- Dotknij nazwy sekcji po prawej, żeby ją wybrać; drugie dotknięcie pokazuje wszystkie jej 32 partie.
- Drugie dotknięcie pola z patternem otwiera go w PATTERN. Na pustym polu powstaje nowy pattern.
- **MENU**: nowa sekcja, nowy fill, duplikat, usuwanie, kopiowanie i wklejanie patternów.
- Nie da się usunąć sekcji, która właśnie gra albo czeka.

Pola u góry dotyczą wybranej sekcji:

| Pole | Znaczenie |
|---|---|
| **LENGTH** | długość 1–64 takty |
| **FILL** | który fill gra przed wejściem do sekcji; „+ New fill” tworzy nowy |
| **TYPE** | section, intro, ending albo fill |
| **POSITION** | kolejność na liście |
| **HARMONY**, **CHORD** | czy sekcja idzie za akordem i nad jakim akordem ją nagrano ([rozdział 10](#10-akordy-i-harmonia)) |

- **Intro** gra raz i samo przechodzi dalej (pole **NEXT** mówi, dokąd).
- **Ending** gra raz i zatrzymuje sekwencer.

Pasek **CHAIN** pod tabelą to kolejność utworu: wybierz sekcję, dotknij **+**, wybierz następną, dotknij **+**.

## 8. PATTERN: nagrywanie i edycja nut

W prawym górnym polu widać, czyj to pattern: partię i sekcję. Dotknięcie przechodzi do następnej partii.

### Nagrywanie

![Widok RECORD](img/pattern-record.png)

1. Wybierz partię i sekcję.
2. **REC**: czerwona ramka miga, wszystko gotowe.
3. **PLAY**: odliczanie, a potem nagrywanie w kółko.
4. **REC** kończy nagrywanie, **STOP** nagrywanie i granie.

Podczas grania REC zaczyna od razu, bez odliczania.

| Pole | Znaczenie |
|---|---|
| **MODE** | **Overdub** dokłada nuty, **Replace** zastępuje stare, **Step** nagrywa krokami bez grania |
| **COUNT-IN** | 0, 1 albo 2 takty odliczania |
| **IN QUANT.** | wyrównanie nagrywanych nut do siatki |
| **LENGTH** | długość patternu |
| **PUNCH IN, PUNCH OUT** | nagrywaj tylko w tych taktach |
| **VELOCITY** | jak zagrane albo stała dynamika |
| **CLICK** | metronom: tylko przy nagrywaniu, zawsze, wcale |

W trybie **Step** każdy klawisz albo akord trafia w miejsce kursora, a kursor idzie o jedno pole siatki dalej.

Nagrywają się też kontrolery, pitch bend i aftertouch. Brzmień się nie nagrywa, wybiera się je w INIT.

### Metronom i odliczanie

![Ekran METRONOME](img/metronome.png)

Tu ustawiasz, na czym słychać klik: **SYSTEM → METRONOME**. Wystarczy raz, zapisuje się w projekcie.

1. W **SYNTH** wybierz syntezator, np. SD1000. **CHANNEL** 10 to zwykle perkusja.
2. Dotknij **HEAR THE ACCENT** i **HEAR THE BEAT**, żeby posłuchać. Dźwięki zmieniasz w **ACCENT** i **BEAT**, głośność w **LEVEL**.
3. W **COUNT-IN** wybierz 1 albo 2 takty odliczania. Potem w PATTERN naciśnij **REC**, a po nim **PLAY**.

- **OUTPUT**: syntezator i słuchawki płytki albo tylko jedno z nich.
- Odliczanie klika zawsze, także gdy **CLICK** jest wyłączony.

### ROLL: nuty

![Widok ROLL](img/pattern-roll.png)

- Pierwsze dotknięcie stawia kursor albo wybiera nutę, drugie wstawia nutę albo ją usuwa.
- Pola u góry zmieniają wybraną nutę: wysokość, miejsce, długość, dynamikę.
- Na pasku **VELOC.** dynamikę rysuje się palcem.
- **Kilka nut naraz:** przytrzymaj palec na nutach i przeciągnij ramkę. Pola zmieniają wtedy wszystkie wybrane.
- Najwygodniej wstawia się palcem przy **VIEW** 1 bar.
- **QUANTIZE** wyrównuje nuty tylko podczas odtwarzania, nagranie zostaje bez zmian.

### STEPS: perkusja

![Widok STEPS](img/pattern-steps.png)

Partie na kanale 10 otwierają się w tym widoku.

- Duże pola to kroki wybranego głosu: dotknięcie wstawia albo usuwa uderzenie, przeciągnięcie zmienia dynamikę, przytrzymanie robi akcent.
- Dotknięcie nazwy głosu wybiera go i gra.
- **SWING** opóźnia co drugą nutę; 66% to triola.

### LIST: dokładne wartości

![Widok LIST](img/pattern-list.png)

Wszystkie zdarzenia patternu po kolei: nuty, CC, program, pitch bend, aftertouch. Dotknij komórki i zmień ją przyciskami **−** i **+**
albo polem u góry. **FILTER** pokazuje jeden rodzaj zdarzeń. Przytrzymanie wiersza: „Insert event” i „Delete event”.

### JOB: działania na taktach

![Widok JOB](img/pattern-job.png)

Wybierz działanie, takty **FROM** i **TO**, naciśnij **EXECUTE**. Jedno UNDO cofa całość.

| Działanie | Co robi |
|---|---|
| QUANTIZE | wyrównuje nuty na stałe |
| HUMANIZE | dodaje losowe odchyłki |
| TRANSPOSE | przesuwa o półtony |
| VELOCITY, GATE TIME | zmienia dynamikę, długość nut |
| COPY, INSERT, DELETE | kopiuje, wstawia, wycina takty |
| SHIFT | przesuwa wszystko w czasie |
| CLEAR | opróżnia takty |
| CRESCENDO | stopniowa zmiana dynamiki |
| EXTRACT | przenosi nuty do innej partii, np. werbel osobno |

Po COPY i INSERT sprawdź długość sekcji: pattern dłuższy od niej gra tylko do jej końca.

## 9. PARTS: partie, mikser i brzmienia

### PARTS

![Ekran PARTS](img/parts.png)

**NEW PART** dodaje partię, **DELETE PART** usuwa ją razem z patternami.

| Pole | Znaczenie |
|---|---|
| **OUTPUT** | syntezator; czerwony = nie jest teraz podłączony |
| **CHANNEL** | kanał MIDI 1–16; na liście widać, kto go już używa |
| **VOLUME**, **PAN** | „—” = SeqH7 nic nie wysyła, instrument zostaje przy swoim |
| **TRANSP.** | transpozycja o półtony; dla perkusji zostaw 0 |
| **MUTE** | wyciszenie |

> **Ważne:** zmiana OUTPUT nie zmienia kanału. Jeśli syntezator słucha tylko jednego kanału, ustaw go też w CHANNEL.

**SEND INIT** wysyła ustawienia jeszcze raz, np. gdy syntezator włączono później.

### MIXER

![Ekran MIXER](img/mixer.png)

- **Suwak** przeciąga się z dowolnego miejsca kolumny, także kilkoma palcami.
- **Górny rząd** to PAN, REVERB albo CHORUS; zmienia go przycisk pod HARMONY.
- Suwaki i górny rząd pokazują to, co gra teraz, także gdy wartość zmienił utwór.
- **LOCK**: głośność zmieniasz tylko Ty, utwór już nie. Nie dotyczy PAN, REVERB i CHORUS.
- **INIT** pod suwakiem otwiera brzmienie tej partii; **BACK** wraca do miksera.
- **MUTE / SOLO**: przycisk MUTE w prawej kolumnie przełącza osiem klawiszy MUTE na SOLO. W SOLO słychać tylko zaznaczone partie. Powrót na MUTE wyłącza SOLO.
- **RESET** ustawia wybranej partii zwykłe wartości.

Partie na tym samym wyjściu i kanale mają wspólną głośność.

### INIT: brzmienie

![Ekran INIT](img/init.png)

1. W **LIST** wybierz listę brzmień: **GM**, **GS** (Roland), **XG** (Yamaha) albo **SD1000** (Ketron).
2. Po lewej dotknij grupy, po prawej brzmienia. Syntezator zmienia je od razu.

- **NO SOUND**: SeqH7 nie wysyła brzmienia i syntezator zostaje przy swoim.
- W GM, GS i SD1000 zestawy perkusyjne grają tylko na kanale 10.
- Własne listy: skopiuj pliki `.ins` (Cakewalk / SONAR) do folderu `/seqh7` na karcie.

## 10. Akordy i harmonia

Patterny mogą iść za akordem, który grasz lewą ręką albo który jest zapisany w utworze. Trzeba ustawić trzy rzeczy.

**1. Skąd biorą się akordy: SYSTEM → INPUTS**

![Ekran INPUTS](img/inputs.png)

- Włącz **CHORDS** przy swojej klawiaturze.
- **LOW KEY, HIGH KEY** – klawisze, z których czytany jest akord.
- **KEYS**: **silent** = te klawisze tylko wybierają akord, **play** = także grają.
- **FINGERS** – sposób grania:

| Sposób | Co nacisnąć |
|---|---|
| **single** | jeden klawisz = dur; z czarnym po lewej moll; z białym po lewej 7; z oboma m7 |
| **fingered** | wszystkie nuty akordu, w dowolnym przewrocie |
| **multi** | jedno z tych dwóch |
| **on bass** | jak fingered, a najniższy klawisz to bas (C/E) |
| **full** | akordy z całej klawiatury |

**Nagrywanie całą klawiaturą:** klawisz **C** albo pad z funkcją **CHORDS** (SYSTEM → MAPPING) wyłącza strefę akordów.
Wszystkie klawisze wtedy grają i się nagrywają, a patterny grają tak, jak je nagrano. Drugie naciśnięcie przywraca akordy.

**2. Jak partie idą za akordem: PARTS → HARMONY**

![Ekran HARMONY](img/harmony.png)

- **USUAL RULES** daje partiom zwykłe reguły: bas, akordy, melodia. Perkusja zostaje bez reguły.
- **FOLLOW** włącza harmonię w sekcjach.
- Regułę jednej partii zmienia się po drugim dotknięciu wiersza:

| Reguła | Działanie |
|---|---|
| off | gra jak nagrane |
| root | przesuwa wszystko o podstawę akordu |
| melody | dopasowuje melodię do skali akordu |
| chord | bierze najbliższe nuty akordu |
| bass | jak melody, z basem z akordów typu C/E |

- **HIGH ROOT**, **LOW NOTE**, **HIGH NOTE** pilnują, żeby partia nie poszła za wysoko ani za nisko.
- **HELD NOTE** mówi, co robi nuta, która trwa przy zmianie akordu.

**3. Nad jakim akordem nagrano patterny: SECTIONS → CHORD**

Bez dobrego CHORD harmonia trafi w złe nuty. Na początku jest CMaj7.

Akord zostaje po puszczeniu klawiszy. Podczas grania wchodzi na najbliższej mierze. Jego nazwa jest na górnej belce.

## 11. SONG: cały utwór

### CHAIN: kolejność

![Ekran CHAIN](img/song-chain.png)

- **ADD** wstawia sekcję wybraną na ekranie SECTIONS. **REPEAT** mówi, ile razy zagra.
- **PLAY** na ekranach SONG gra utwór od wybranego kroku. Na innych ekranach PLAY gra sekcje.
- Drugie dotknięcie kroku podczas grania przechodzi do niego.
- **AT END**: po ostatnim kroku **Stop** albo **Loop**.
- Wybranie sekcji na PLAY przejmuje granie; do utworu wraca STOP i PLAY na ekranie SONG.

### TRACKS: co gra w każdym takcie

![Ekran TRACKS](img/song-tracks.png)

Podgląd utworu. Drugie dotknięcie taktu otwiera jego pattern. Przytrzymaj i przeciągnij, żeby wybrać takty, a **JOB** otworzy je w JOB.

### CONTROL: tempo i brzmienia w utworze

![Ekran CONTROL](img/song-control.png)

- **TEMPO** – zmiany tempa: wybierz takt, **ADD**, ustaw tempo.
- **INIT** – zmiany brzmienia, głośności, panoramy i efektów partii.

Zmiana obowiązuje do następnej i przesuwa się razem ze swoim krokiem.

### CHORDS: akordy utworu

![Ekran CHORDS](img/song-chords.png)

- **ADD** wstawia akord w wybranym miejscu; dotknięcie wybranego akordu otwiera listę.
- **REC przy zatrzymanym utworze:** graj akordy po kolei, kursor sam idzie dalej o **STEP**.
- **REC podczas grania:** akordy trafiają tam, gdzie je zagrasz.
- **N.C.** = bez akordu, patterny grają jak nagrane.

Akordy słychać tylko w sekcjach z włączoną harmonią ([rozdział 10](#10-akordy-i-harmonia)).

## 12. Projekty i karta SD

![Ekran FILES](img/files.png)

Ekran **SYSTEM → FILES**:

| Przycisk | Działanie |
|---|---|
| **OPEN** | otwiera projekt; pyta, gdy coś gra albo są niezapisane zmiany |
| **SAVE** | zapisuje otwarty projekt; poprzednia wersja zostaje jako `.bak` |
| **SAVE AS…** | zapisuje pod nową nazwą |
| **NEW** | pusty projekt |
| **RENAME…**, **COPY**, **DELETE…** | dotyczą projektu wybranego na liście |
| **IMPORT…** | pliki MIDI, drugi raz style Yamahy, trzeci raz znowu projekty; zaczyna od listy pokazanej ostatnio |

> Zmiany nie zapisują się same. Przed wyłączeniem naciśnij **SAVE**.

Foldery na karcie powstają same:

| Folder | Zawartość |
|---|---|
| `/seqh7/projects` | projekty |
| `/seqh7/midi` | pliki MIDI do importu |
| `/seqh7/ymstyle` | style Yamahy do importu |
| `/seqh7` | listy brzmień `.ins` i ustawienia urządzeń |

W trzech pierwszych możesz na komputerze zakładać **podfoldery**. Na liście otwiera je drugie dotknięcie, a wyżej wraca „..” albo BACK.
SAVE zapisuje projekt tam, skąd go otwarto. Nowy plik powstaje w folderze widocznym na ekranie.

Wyjęcie karty nie przerywa grania.

## 13. Import plików MIDI i stylów Yamahy

![Pliki do importu](img/import-files.png)

1. Skopiuj pliki na kartę: `.mid` do `/seqh7/midi`, style (`.sty`, `.prs` i podobne) do `/seqh7/ymstyle`.
2. **SYSTEM → FILES → IMPORT…**, wybierz plik, **LOOK IN**.

![Ekran IMPORT](img/import.png)

3. W **OUTPUT** wybierz syntezator. Dotknięciem kafelków pomijasz partie, których nie chcesz.
4. **IMPORT** tworzy nowy projekt. Na karcie pojawi się dopiero po SAVE.

**Pliki MIDI:** **SPLIT** dzieli utwór na sekcje; „auto” używa znaczników z pliku albo szuka powtórzeń. Po imporcie PLAY gra cały utwór.
Zmiany metrum nie są obsługiwane.

**Style Yamahy:** powstają sekcje Intro, Main, Ending i Fill, reguły harmonii i zestawy One Touch.
Żeby styl szedł za lewą ręką, włącz akordy w **SYSTEM → INPUTS**.
**SOUNDS**: „GM” dla zwykłych syntezatorów, „Yamaha” dla instrumentów Yamahy, „no” nie wysyła brzmień.

## 14. Syntezatory: DEVICES

![Ekran DEVICES](img/devices.png)

Każde podłączone urządzenie USB pojawia się samo i można je wybrać w **PARTS → OUTPUT**.

**Własny instrument** (**+ NEW INSTRUMENT**) łączy kilka urządzeń albo ustala stały kanał. Ma do 6 stref, a każda ma swoje wyjście, kanał, zakres klawiszy i transpozycję.

Przykłady:

- *Syntezator na jednym kanale:* strefa z **CHANNEL** = kanał syntezatora. Każda partia skierowana na ten instrument zagra, bez względu na swój kanał.
- *Perkusja z dwóch urządzeń:* strefa 1 niskie klawisze na jednym, strefa 2 wysokie na drugim.
- *Dwa syntezatory unisono:* dwie strefy z pełnym zakresem.

**MIDI CLOCK** włącza zegar, Start i Stop dla danego wyjścia. Na początku ma go tylko OUT-A. Włącz go automatom perkusyjnym, które mają grać równo.

SeqH7 pamięta urządzenia i wraca do nich po ponownym podłączeniu. Usuniętego sprzętu pozbywasz się przez **MENU → Delete instrument**.

## 15. Kontrolery i MIDI learn

![Ekran MAPPING](img/mapping.png)

**SYSTEM → MAPPING** przypisuje pady i przyciski do 49 funkcji: sekcje, transport, fill, mute, prawa ręka, One Touch, akordy.

1. Dotknij funkcji, np. **SECTION 1**.
2. **LEARN**: pole robi się bursztynowe.
3. Naciskaj pady po kolei, każdy dostanie następną funkcję. **STOP LEARNING** kończy.

Nauczony pad przestaje grać nuty. Pokręteł i suwaków nauczyć się nie da. Przypisania są wspólne dla wszystkich projektów.

**Korg nanoKONTROL** działa bez nauki:

| Funkcja | nanoKONTROL2 | nanoKONTROL (1.) |
|---|---|---|
| sekcje 1–8 | S | górne przyciski 1–8 |
| mute 1–8 (na MIXER także solo) | M | dolne przyciski 1–8 |
| wybór partii | R | – |
| głośność partii (dynamika kroków na PATTERN) | suwaki | suwaki 1–8 |
| pan na PLAY, na innych ekranach pola u góry | pokrętła | pokrętła 1–8 |
| następne sekcje / partie | MARKER ◀ ▶ / TRACK ◀ ▶ | górny 9 / dolny 9 |
| tempo | SET + pokrętło 8 | pokrętło 9 |

Suwak trzeba „złapać”: głośność rusza dopiero, gdy suwak minie obecną wartość. Trójkąt w mikserze pokazuje, gdzie on stoi.

**M-Audio Oxygen Pro Mini**: PLAY, STOP, RECORD, `<<`, `>>` i LOOP działają od razu, a pady przypisuje się w MAPPING.

## 16. Klawiatura komputerowa

| Klawisz | Funkcja |
|---|---|
| spacja | start / stop |
| Ctrl+spacja | PANIC |
| F1–F8, F9 / F10 | sekcje, poprzednie / następne 8 |
| F11 | fill |
| 1–8, 9 / 0 | mute partii, poprzednie / następne 8 |
| ↑ ↓ (PLAY) | tempo; Shift ×10, Ctrl 0,01 |
| R | nagrywanie |
| T, K, L | SWITCH, metronom, wyjścia metronomu |
| C | strefa akordów: wyłącz, włącz |
| Shift+1–4, Shift+5–8 | R1–R4, One Touch 1–4 |
| Ctrl+S, Ctrl+Z, Ctrl+Y | zapisz, cofnij, ponów |
| Ctrl+C, Ctrl+X, Ctrl+V | kopiuj, wytnij, wklej pattern (SECTIONS) |
| F12, Ctrl+1–6 | PLAY, zakładki 1–6 |
| X, I | mikser, brzmienie (INIT) wybranej partii |
| M, Esc | menu, wstecz |
| strzałki, Enter, Insert, Delete | wybór, otwórz, dodaj, usuń |
| `[` `]`, `+` `−` | które pole, zmiana wartości |

Pasek na dole ekranu podpowiada klawisze dla bieżącego ekranu.

## 17. Enkoder

Enkoder z przyciskiem obsługuje cały ekran bez dotykania.

- **Obrót** wybiera, **naciśnięcie** wchodzi albo wykonuje, **przytrzymanie** wraca.
- Najpierw wybierasz obszar ekranu, potem miejsce w nim. Na polu z wartością naciśnij i kręć; szybki obrót zmienia szybciej.
- **Najszybciej:** dotknij palcem i od razu kręć. Pole, tempo i suwak zmieniasz, a z pliku, partii albo komórki przechodzisz do następnej.
- Pasek na dole mówi, co enkoder teraz robi.

## 18. Gdy coś nie działa

**Klawiatura gra na syntezatorze, a partia sekcji milczy.**
Najczęściej partia ma inny kanał niż ten, którego słucha syntezator. Sprawdź **PARTS → CHANNEL** albo zrób własny instrument ze stałym kanałem ([rozdział 14](#14-syntezatory-devices)).

**Partia w ogóle nie gra.** Po kolei:

1. Czy nie jest wyciszona (**MUTE**) albo czy inna partia nie ma **SOLO** (napis „NO SOLO”)?
2. Czy OUTPUT nie jest czerwony, czyli niepodłączony?
3. Czy w mikserze rusza się pasek aktywności? Jeśli tak, SeqH7 wysyła nuty i szukać trzeba w syntezatorze lub kablu.
4. Czy ma pattern w tej sekcji (ekran SECTIONS)?

**Nie słychać metronomu ani odliczania.** W **SYSTEM → METRONOME** wybierz w **SYNTH** podłączony syntezator. Czerwona nazwa znaczy, że nie jest podłączony.

**Nuta zawisła.** **MENU → PANIC** albo Ctrl+spacja.

**Syntezator ma złe brzmienie.** **PARTS → SEND INIT**. Jeśli to nie pomaga, wybierz inną listę w INIT albo **NO SOUND**.

**Głośność sama się zmienia.** Steruje nią utwór. Włącz **LOCK** w mikserze.

**Automat perkusyjny rusza sam.** Dostaje Start z SeqH7. Wyłącz mu **MIDI CLOCK** w DEVICES.

**Automat perkusyjny nie idzie równo.** Włącz **MIDI CLOCK** jego wyjścia i ustaw w nim zegar zewnętrzny.

**Harmonia gra złe nuty.** Sprawdź **CHORD** sekcji: musi to być akord, nad którym nagrano patterny.

**Klawisze lewej ręki nie grają.** W INPUTS pole **KEYS** jest na „silent”.

**Urządzenie USB nie działa albo znika.** Użyj huba z własnym zasilaczem, wepnij je ponownie. Ile urządzeń SeqH7 widzi, pokazuje **SYSTEM → INFO**.

**Fizyczny suwak nie działa.** Przesuń go przez obecną wartość, wtedy ją „złapie”.

Zgłaszając błąd, podaj wersję z **SYSTEM → INFO**, co grało, na jakim wyjściu i kanale, i zrób zdjęcie ekranu.

![Ekran INFO](img/info.png)

## 19. Ograniczenia

Pola z napisem „Coming soon” jeszcze nie działają. W wersji 1.0 nie będzie: SysEx, EXPRESSION i dowolnych CC jako ustawień partii,
zmian metrum w utworze, eksportu do pliku MIDI, MIDI learn dla pokręteł ani kopiowania samych wybranych nut.

| | Najwięcej |
|---|---|
| partie | 32 |
| sekcje razem z fillami | 64 |
| długość patternu i sekcji | 64 takty |
| kroki chain | 128, każdy do 99 powtórzeń |
| zmiany tempa / zmiany INIT / akordy w utworze | 128 / 128 / 512 |
| instrumenty w DEVICES | 64, po 6 stref |
| urządzenia USB-MIDI naraz | 8 |
