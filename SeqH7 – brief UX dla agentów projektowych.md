# SeqH7 – brief UX dla agentów projektowych

Dec 19, 2026 · @Slav

## 1. Zadanie dla agenta

Zaprojektuj kompletny UX sprzętowego sekwencera MIDI SeqH7: architekturę ekranów, nawigację, układy ekranów i przypisanie wszystkich elementów sterujących. Projekt ma działać na jednym ekranie dotykowym 800×480 z klawiaturą USB i kontrolerem MIDI, bez myszy.

- Ten brief jest kompletny: nie masz dostępu do innych dokumentów ani do kodu. Czego brakuje, oznacz jako założenie i idź dalej.
- Projektujesz zachowanie i układ, nie kod. Nie wybieraj biblioteki GUI, ale nie projektuj niczego, czego mikrokontroler nie narysuje (sekcja 3).
- Odpowiedź ma mieć strukturę z sekcji 7. Kilku agentów dostaje ten sam brief; wyniki będą porównywane według sekcji 8.
- Pisz po polsku. Nazwy ekranów i funkcji mogą być angielskie, jeśli tak jest czytelniej na urządzeniu.

## 2. Produkt, użytkownik, scenariusze

SeqH7 to samodzielny sekwencer MIDI w stylu Yamaha QY700, łączący sekwencer liniowy z patternowym modelem aranżacji znanym z keyboardów aranżerskich. Steruje zewnętrznymi instrumentami przez MIDI DIN; dziś głównie modułem Ketron SD1000.

**Użytkownik:** jedna osoba, muzyk-amator i inżynier elektronik. Zna sekwencery sprzętowe (QY700, Motif ES), aranżery (Ketron, GigLad) i Mobile Music Sequencer. Ceni szybki dostęp do funkcji i pełną kontrolę nad MIDI bardziej niż efektowny wygląd.

**Scenariusze, które UX musi obsłużyć (w kolejności ważności):**

1. **Granie na żywo z sekcjami** – start, przełączanie sekcji (A/B/…, fill przed sekcją docelową), mute partii, tempo, metronom. Ręce na klawiaturze muzycznej albo nanoKONTROL, wzrok tylko zerka na ekran.
2. **Budowanie aranżacji** – tworzenie sekcji, przypisywanie patternów do partii, długości, kolejność sekcji (Song / Pattern Chain).
3. **Nagrywanie i edycja patternu** – nagranie z klawiatury MIDI (Replace, Overdub, Punch, Step), kwantyzacja, edycja nut i kontrolerów (event list, piano roll).
4. **Konfiguracja instrumentów** – partie (port, kanał), konfiguracje INIT (Program/Bank Change, CC, SysEx) i ich wywoływanie.
5. **Pliki** – zapis i odczyt projektu, import SMF 0/1, import i eksport INIT (JSON) z karty microSD.

**Styl pracy:** sesje w domu przy biurku; urządzenie stoi obok instrumentu, ekran w odległości 50–80 cm. W perspektywie także scena: słabsze światło, mniej czasu na patrzenie.

## 3. Sprzęt i ograniczenia

UX ma korzystać wyłącznie z wejść i wyjść z tabeli; myszy nie ma. Pozycje oznaczone „planowane” można wykorzystać, ale projekt musi działać także bez nich.

| Element | Parametry | Stan |
| --- | --- | --- |
| Ekran | 5", 800×480 px, RGB565 (65 tys. kolorów), dwa bufory ramki, przełączanie w wygaszaniu pionowym | działa |
| Dotyk | pojemnościowy, wielopunktowy (GT911), na całym ekranie | sprzęt jest, obsługi brak |
| Klawiatura USB | pełna klawiatura PC przez hub USB, tryb boot (6 klawiszy naraz + modyfikatory) | działa |
| Korg nanoKONTROL (1. generacja) | 9 pasków: suwak, pokrętło, 2 przyciski; 6 przycisków transportu (REW, PLAY, FF, LOOP, STOP, REC); przycisk SCENE (4 sceny w samym kontrolerze); tylko wysyła MIDI, diody sterowane lokalnie | działa (scena 1) |
| Korg nanoKONTROL2 | 8 pasków: suwak, pokrętło, S/M/R; transport, TRACK ◀▶, CYCLE, MARKER SET ◀▶ | mapa jest, egzemplarza brak |
| Klawiatura muzyczna MIDI | przez MIDI IN (DIN) albo USB-MIDI | planowane |
| Przycisk USER na płytce | jeden przycisk, dziś start/stop | działa |
| Diody | 4 LED na płytce: zielona, pomarańczowa, czerwona, niebieska | działa |
| Dźwięk z płytki | gniazdo słuchawkowe, dziś tylko klik metronomu | działa |
| Enkodery / klawisze sprzętowe | własny panel (enkodery, przyciski) | planowane, kształt otwarty |
| Pamięć | karta microSD na projekty i pliki | planowane |

**Ograniczenia, których projekt nie może łamać:**

- Procesor Cortex-M7 600 MHz, bez GPU 3D (jest tylko akcelerator 2D do wypełnień i kopiowania). Rysowanie nie może opóźniać silnika MIDI: odtwarzanie ma priorytet nad ekranem.
- Odświeżanie: zmiany stanu w czasie grania (pozycja, sekcja, aktywność MIDI) widoczne w ciągu 50 ms. Pełne przerysowanie ekranu jest dozwolone, ale animacji i przewijania płynnego jak w telefonie nie zakładaj.
- Czcionki bitmapowe w kilku stałych rozmiarach; brak skalowania tekstu w locie. Polskie znaki są wymagane.
- Ekran 5" z odległości 50–80 cm: najmniejszy tekst, który ma być czytany w trakcie grania, to ok. 16 px wysokości; cel dotykowy minimum ok. 48×48 px.
- Klawiatura USB i nanoKONTROL mogą być odłączone w każdej chwili. Podstawowa obsługa (start/stop, wybór sekcji, nawigacja) musi być możliwa samym dotykiem.

## 4. Model danych i funkcje do obsłużenia

UX musi dać dostęp do wszystkich obiektów i funkcji z tej sekcji, także tych jeszcze niezaimplementowanych. Kolumna „Stan” mówi, co już działa w firmware. Numery FR odnoszą się do specyfikacji funkcjonalnej v0.2 i warto je przywoływać w projekcie.

### Obiekty

| Obiekt | Co to jest | Ważne liczby i reguły | Stan |
| --- | --- | --- | --- |
| Projekt (utwór) | całość: partie, sekcje, ścieżki sterujące, tempo, metrum | tempo 25–300 BPM (z dokładnością 0,01); metrum np. 4/4, 3/4, 7/8 | częściowo |
| Partia (Part) | slot instrumentu: port wyjścia (OUT-A / OUT-B), kanał MIDI, przypisane INIT, parametry, mute (FR-012) | maksymalnie 32 partie (FR-001) | port, kanał, mute |
| Klip (Clip) | materiał MIDI jednej partii: kompletny strumień (nuty, CC, pitch bend, Program Change, SysEx); kanał bierze z partii (FR-002, FR-013) | w Pattern Mode klip = pattern | odtwarzanie |
| Sekcja (Section) | zestaw patternów, po jednym na partię (FR-014, FR-015) | 1–64 takty (FR-022); pattern 1–64 takty, domyślnie 4 (FR-021); krótszy pattern się zapętla, więc możliwa polimetria (FR-016); pattern użyty w innej sekcji jest kopią (FR-019) | działa |
| Fill | sekcja grana raz, bez pętli, przed sekcją docelową (FR-023) | sekcja wskazuje swój fill; żądanie tej samej sekcji gra jej fill | działa |
| Ścieżki sterujące | osobne tory poza partiami: tempo, metrum, zmiany sekcji, akordy, wywołania INIT (FR-003) | nie wliczają się do limitu 32 | brak |
| INIT | statyczna konfiguracja instrumentu: Bank/Program Change, CC, SysEx, pauzy; biblioteka niezależna od partii; partia może mieć kilka; wywoływana ręcznie albo zdarzeniem, nigdy sama (FR-005–FR-011) | import/eksport JSON (FR-020) | brak |
| Akordy | Chord Track i transpozycja sekcji jak w Mobile Music Sequencer (FR-032) | model do ustalenia | brak |

### Tryby i funkcje

- **Pattern Mode (sekcje na żywo):** aktywna sekcja gra w pętli; żądanie innej sekcji czeka (sekcja oczekująca) i wchodzi na granicy taktu albo na końcu sekcji – tryb do wyboru (FR-018, FR-024); ostatnie żądanie wygrywa; fill gra przed sekcją docelową; żądanie w trakcie fillu zmienia cel. Źródła żądań: ekran, klawisz sprzętowy, komunikat MIDI, ścieżka sterująca (FR-017). *Działa.*
- **Song Mode (liniowy):** utwór budowany z sekcji jak w Mobile Music Sequencer (FR-031); Pattern Chain – lista sekcji z powtórzeniami do grania po kolei (FR-033). *Brak.*
- **Transport i tempo:** start, stop, pozycja (takt:miara:tik, 480 PPQN), tempo, synchronizacja MIDI Clock i MTC jako master lub slave (FR-025). *Start/stop/tempo działają, wysyłanie MIDI Clock działa.*
- **Mute partii.** *Działa.*
- **Metronom (FR-034):** wł./wył.; wyjścia: nuty MIDI, dźwięk z płytki lub oba; port, kanał, nuta i dynamika akcentu oraz zwykłej miary; głośność dźwięku z płytki. Otwarte: tryby jak w QY700 (tylko przy nagrywaniu / zawsze), przedtakt, inna miara klikania niż metrum. *Działa, bez ekranu ustawień.*
- **Nagrywanie i edycja jak w QY700 (FR-026–FR-029):** Replace, Overdub, Punch in/out, Step; lista zdarzeń; widok ścieżek (Track View); operacje na zakresach (jobs: kopiuj, wstaw, usuń, transponuj itd.); efekty odtwarzania; pełny piano roll z edycją kontrolerów; humanizacja; kwantyzacja do wybranej wartości nuty. *Brak.*
- **Pliki:** projekt na microSD; import SMF 0 i 1 (FR-030); import/eksport INIT jako JSON. *Brak.*
- **Monitor MIDI:** aktywność per kanał na wyjściu (dziś pasek 16 kanałów OUT-A). *Działa.*

## 5. Stan obecny i jego problemy

Dzisiejszy interfejs to jeden ekran diagnostyczny bez tekstu, zbudowany do testowania silnika; nie jest punktem wyjścia, który trzeba zachować.

**Ekran (od góry):**

- Belka 40 px: zielona przy graniu, szara po zatrzymaniu. Po lewej 4 kwadraty USB (zasilanie, urządzenie, kontroler MIDI, klawiatura) i 2 kwadraty metronomu (wyjście MIDI, wyjście płytki). Po prawej 4 pola miar taktu.
- Rząd bloków sekcji: aktywna podświetlona, oczekująca miga na żółto, fill na fioletowo. Pod spodem pasek postępu sekcji.
- Trzy rzędy po 16 kroków: kroki z nutami pomarańczowe, bieżący biały; znacznik mute z lewej.
- Na dole 16 pól aktywności kanałów MIDI (jasność = dynamika, kanał 10 pomarańczowy).

**Sterowanie dziś:**

| Funkcja | Klawiatura USB | nanoKONTROL (1. gen., scena 1) |
| --- | --- | --- |
| start / stop | Spacja; Esc = stop | PLAY / STOP |
| sekcja | F1–F12; ← → poprzednia/następna | górne przyciski 1–9; REW / FF |
| tempo | ↑ ↓ = − ±1 BPM, z Shift ±10 | pokrętło 1: 60–187 BPM |
| mute partii | 1–9, 0 | dolne przyciski 1–9 |
| tryb przełączania sekcji (takt / koniec) | T | brak |
| metronom wł./wył. / wyjścia | K / L | LOOP / REC |

Przycisk USER = start/stop. Diody: zielona = gra, pomarańczowa = każda miara, niebieska = każdy takt (szybko miga przy oczekującej sekcji), czerwona = przepełnienie bufora MIDI.

**Znane problemy:**

1. Brak tekstu: nazwy sekcji, tempo, pozycja, numery partii i komunikaty są niewidoczne.
2. Widać tylko 3 partie z 32 i tylko jeden takt patternu.
3. Stan ukryty: tryb przełączania sekcji i tempo trzeba zapamiętać; nanoKONTROL ma 9 pasków, a ekran nie pokazuje, który pasek steruje czym.
4. Mapowanie klawiszy i CC jest sztywne w kodzie; nie ma ekranu do jego zmiany ani podglądu (np. trybu „learn”).
5. Dotyk nieużywany; nie ma żadnej nawigacji między ekranami ani edycji czegokolwiek.
6. Zatrzymanie i ponowny start, pomyłkowe naciśnięcia (np. REC przełączający wyjścia metronomu) nie dają żadnej informacji zwrotnej poza błyskiem ramki.

## 6. Wymagania UX

Wymagania „musi” są twarde; „powinien” można złamać z uzasadnieniem.

**Granie na żywo**

- UX-01 (musi): Ekran główny w czasie grania pokazuje bez żadnego dotknięcia: stan transportu, tempo, metrum, pozycję (takt i miarę), aktywną sekcję, sekcję oczekującą lub fill, tryb przełączania, stan metronomu, mute wszystkich używanych partii.
- UX-02 (musi): Przełączenie sekcji, start/stop i mute partii to jedna akcja z każdego źródła (dotyk, klawiatura, nanoKONTROL), bez wcześniejszej nawigacji.
- UX-03 (musi): Stan oczekiwania (sekcja czeka na takt, fill w toku) jest czytelny kątem oka z 80 cm.
- UX-04 (powinien): Nawigacja po innych ekranach nie zatrzymuje odtwarzania, a powrót do ekranu grania to jedna akcja.

**Nawigacja i struktura**

- UX-05 (musi): Jedna spójna metafora nawigacji dla dotyku i klawiatury (np. zakładki, stos ekranów, menu), z jednoznacznym „wstecz”.
- UX-06 (musi): Każda funkcja z sekcji 4 ma swoje miejsce w mapie ekranów, także te niezaimplementowane.
- UX-07 (powinien): Najczęściej używane funkcje osiągalne w ≤2 krokach z ekranu głównego.
- UX-08 (musi): Obsługa 32 partii i 64 sekcji mimo małego ekranu (stronicowanie, przewijanie, grupy, banki – do zaprojektowania).

**Edycja**

- UX-09 (musi): Edycja liczb (tempo, długość, kanał, nuta) działa z dotyku, z klawiatury i z pokrętła nanoKONTROL; zaproponuj jeden wspólny model „aktywnego parametru”.
- UX-10 (musi): Wprowadzanie nazw (sekcje, projekt, INIT) z klawiatury USB; bez klawiatury – klawiatura ekranowa.
- UX-11 (musi): Operacje niszczące (usuń sekcję, wyczyść pattern, nadpisz plik) mają cofnięcie albo potwierdzenie; zaproponuj zakres undo.
- UX-12 (powinien): Edytory nut (lista zdarzeń, piano roll, siatka kroków) spójne między sobą i z kwantyzacją.

**Sterowanie sprzętowe**

- UX-13 (musi): Pełna, spójna mapa klawiatury USB (skróty globalne i kontekstowe) oraz mapa nanoKONTROL i nanoKONTROL2. Ekran zawsze pokazuje, czym sterują paski kontrolera w bieżącym kontekście.
- UX-14 (powinien): Mapowanie kontrolera MIDI edytowalne (tryb „learn”), z zapisem w projekcie lub globalnie.
- UX-15 (powinien): Diody płytki i klik metronomu współpracują z ekranem (np. LED jako sygnał oczekiwania).

**Wygląd i czytelność**

- UX-16 (musi): Ciemny motyw; kolor niesie znaczenie, a nie dekorację (np. jeden kolor = stan oczekiwania wszędzie); zgodność z ograniczeniami z sekcji 3 (czcionki bitmapowe, cel dotykowy ≥48 px).
- UX-17 (musi): Każda akcja z klawiatury lub kontrolera daje widoczne potwierdzenie (np. krótki komunikat „Metronom: tylko MIDI”).
- UX-18 (powinien): Stan podłączonych urządzeń (USB, MIDI IN, synchronizacja) widoczny, ale nie zabierający miejsca graniu.

## 7. Czego oczekuję w odpowiedzi

Odpowiedź ma te rozdziały, w tej kolejności. Tekst zwięzły, konkret ważniejszy niż uzasadnienia.

1. **Koncepcja w 5–10 zdaniach** – główna idea interfejsu i metafora nawigacji; czym różni się od QY700 i od aranżera.
2. **Mapa ekranów** – wszystkie ekrany i przejścia między nimi (diagram Mermaid albo wcięta lista), z oznaczeniem, który ekran pokrywa które FR.
3. **Ekran główny (granie)** – makieta w siatce 800×480 px: współrzędne i rozmiary stref, przykładowa treść każdej strefy, rozmiary czcionek, kolory i ich znaczenie. Makieta jako SVG albo jako dokładny opis z wymiarami; ASCII tylko jako dodatek.
4. **Pozostałe kluczowe ekrany** – co najmniej: aranżacja (sekcje × partie), edycja patternu, partie i INIT, metronom/ustawienia, pliki. Dla każdego makieta jak wyżej oraz co pokazuje i jakie akcje oferuje.
5. **Model interakcji** – jak działają: wybór, aktywny parametr, edycja liczb, wstecz, potwierdzenia, undo, klawiatura ekranowa, komunikaty.
6. **Mapy sterowania** – tabela klawiatury USB (globalne + per ekran), tabela nanoKONTROL i nanoKONTROL2 (per kontekst), gesty dotykowe.
7. **Stany i informacja zwrotna** – jak wyglądają: zatrzymany, gra, sekcja oczekuje, fill, nagrywanie, brak urządzenia, błąd (np. brak karty).
8. **Fazowanie** – kolejność wdrażania ekranów w 3–4 etapach, od tego, co daje najwięcej przy obecnym stanie firmware (sekcja 4, kolumna „Stan”).
9. **Założenia i pytania** – lista przyjętych założeń i pytań, które zmieniłyby projekt.

## 8. Kryteria oceny i pytania otwarte

Projekty będą porównywane według tych kryteriów; waga w nawiasie.

| Kryterium | Pytanie przy ocenie | Waga |
| --- | --- | --- |
| Granie na żywo | Czy wszystko z UX-01–UX-04 da się zrobić jednym ruchem i odczytać kątem oka? | 25% |
| Kompletność | Czy każda funkcja z sekcji 4 ma miejsce w mapie ekranów? | 20% |
| Spójność sterowania | Czy dotyk, klawiatura i nanoKONTROL działają według jednego modelu? | 20% |
| Wykonalność | Czy projekt mieści się w ograniczeniach z sekcji 3 (800×480, czcionki bitmapowe, bez animacji, priorytet silnika MIDI)? | 15% |
| Precyzja makiet | Czy z makiet da się zakodować ekran bez zgadywania wymiarów? | 10% |
| Fazowanie | Czy etap 1 jest mały, użyteczny i zgodny z tym, co już działa? | 10% |

**Pytania otwarte – zaproponuj odpowiedź i uzasadnij:**

- Jak pomieścić 32 partie i 64 sekcje na ekranie 5": banki, strony, grupy, zoom?
- Czy edycja patternu to siatka kroków, piano roll czy oba (i kiedy który)?
- Jak zmapować 9 pasków nanoKONTROL na 32 partie (banki partii, przełączanie scen kontrolera, tryby)?
- Czy przycisk SCENE nanoKONTROL (4 sceny w kontrolerze) wykorzystać jako przełącznik trybów sekwencera?
- Jaki minimalny własny panel sprzętowy (enkodery, przyciski) dałby największą poprawę i jak go wpiąć w ten sam model?
- Jak pokazać polimetrię (patterny różnej długości w jednej sekcji) i stan fillu?
- Jak komunikat MIDI przełączający sekcje (Program Change, nuta czy CC) powinien być konfigurowany z poziomu UI?
