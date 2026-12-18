# Definicje instrumentów (Cakewalk / SONAR .ins)

Każdy plik `*.ins` z tego folderu jest wczytywany przy starcie symulatora
(menu *Definicja → Wczytaj ponownie* bez restartu). Na płytce ten sam
czytnik (`core/src/ins.c`) będzie ładował je z karty microSD.

- `gm.ins` – General MIDI + perkusja GM (szablon do własnych plików).
- Wrzuć tu definicję Ketrona SD1000 i pozostałych urządzeń. Pliki z SONAR-a
  leżą zwykle w `%APPDATA%\Cakewalk\...` (np. `Master.ins`, `Roland.ins`).

W symulatorze: *MIDI OUT* → port, potem *Definicja* (kanały 1–16)
i ewentualnie *Definicja ch10* (np. osobna definicja zestawów perkusji).
Wybór zapamiętuje się dla danego portu w `seqsim.ini`.

Sprawdzenie pliku bez symulatora:
`build\sim\Release\ins_dump.exe instruments\plik.ins`
(albo `-i "Nazwa instrumentu" -b BANK`, gdzie BANK = MSB*128+LSB).
