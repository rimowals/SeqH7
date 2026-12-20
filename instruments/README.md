# Definicje instrumentów (Cakewalk / SONAR .ins)

Każdy plik `*.ins` z tego folderu jest wczytywany przy starcie symulatora
(menu *Definicja → Wczytaj ponownie* bez restartu). Cztery poniższe są też
wbudowane w program (ekran INIT) przez `tools/ins2c.ps1`. Inne pliki
skopiuj na kartę microSD do folderu `/seqh7`.

- `gm.ins` – General MIDI + perkusja GM (szablon do własnych plików).
- `gs.ins` – Roland GS, brzmienia SC-88 z wariantami (bank w CC 0), według
  instrukcji SC-88Pro: https://dosdays.co.uk/media/midi/SC-88PRO_OM.pdf
- `xg.ins` – Yamaha XG (wariant w CC 32, efekty CC 0 = 64, zestawy CC 0 = 126
  i 127), według listy S-YXG50 zebranej przez użytkowników:
  https://docs.google.com/spreadsheets/d/1wzCzymKyAXZobQqsGkxwWAxOylRi-4L_hZM_BfiGZjo/edit
- `ketron_sd1000.ins` – Ketron SD1000, banki A–D (CC 0 = 0, 1, 10, 11) i zestawy,
  według instrukcji: https://shop.ketron.it/images/ketron/manualiPdf/SD1000_web.pdf

Instrument o nazwie „X Drums” to zestawy perkusyjne listy „X”.

- Wrzuć tu definicje pozostałych urządzeń. Pliki z SONAR-a
  leżą zwykle w `%APPDATA%\Cakewalk\...` (np. `Master.ins`, `Roland.ins`).

W symulatorze: *MIDI OUT* → port, potem *Definicja* (kanały 1–16)
i ewentualnie *Definicja ch10* (np. osobna definicja zestawów perkusji).
Wybór zapamiętuje się dla danego portu w `seqsim.ini`.

Sprawdzenie pliku bez symulatora:
`build\sim\Release\ins_dump.exe instruments\plik.ins`
(albo `-i "Nazwa instrumentu" -b BANK`, gdzie BANK = MSB*128+LSB).
