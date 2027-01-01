# SeqH7 – User Manual

Software version: 1.0.0-beta.11 · [Wersja polska](instrukcja.pl.md)

![Start screen](img/start.png)

SeqH7 is a MIDI sequencer with a touch screen. You record short patterns, build sections from them (verse, chorus, fill)
and build a whole song from the sections. You can also play live, as on an arranger keyboard: switch sections, control the chords
with your left hand and play several sounds at once with your right. SeqH7 makes no sound of its own (except the metronome); it drives your synthesizers.

Words in **BOLD CAPITALS** are written the way they appear on the screen.

## Contents

1. [Connections](#1-connections)
2. [The first 10 minutes](#2-the-first-10-minutes)
3. [How a song is built](#3-how-a-song-is-built)
4. [Using the screen](#4-using-the-screen)
5. [PLAY: performing live](#5-play-performing-live)
6. [Right hand and One Touch](#6-right-hand-and-one-touch)
7. [SECTIONS](#7-sections)
8. [PATTERN: recording and editing notes](#8-pattern-recording-and-editing-notes)
9. [PARTS: parts, mixer and sounds](#9-parts-parts-mixer-and-sounds)
10. [Chords and harmony](#10-chords-and-harmony)
11. [SONG: the whole song](#11-song-the-whole-song)
12. [Projects and the SD card](#12-projects-and-the-sd-card)
13. [Importing MIDI files and Yamaha styles](#13-importing-midi-files-and-yamaha-styles)
14. [Synthesizers: DEVICES](#14-synthesizers-devices)
15. [Controllers and MIDI learn](#15-controllers-and-midi-learn)
16. [Computer keyboard](#16-computer-keyboard)
17. [Encoder](#17-encoder)
18. [Troubleshooting](#18-troubleshooting)
19. [Limits](#19-limits)

---

## 1. Connections

| Socket | What it is for |
|---|---|
| **MIDI OUT** (DIN, on the shield) | a synthesizer; on the screen this output is called **OUT-A** |
| **MIDI IN** (DIN, on the shield) | a MIDI keyboard |
| **CN18** (USB-C) | USB-MIDI keyboards and synthesizers, a controller, a computer keyboard; several at once through a hub |
| **headphones** | the metronome |
| **microSD** | projects, files to import, sound lists (FAT32 or exFAT) |

- Up to 8 USB MIDI devices can be connected at the same time.
- Several synthesizers powered from USB draw too much current: use a hub **with its own power supply**.
- A hub with a USB-A plug needs a USB-C (plug) → USB-A (socket) adapter.
- You can connect and disconnect devices while playing. Unplugging one stops nothing.

The letters in the top right corner show what is present (filled = yes):
**K** computer keyboard, **N** nanoKONTROL, **I** MIDI input, **S** SD card (red = the card cannot be read).

## 2. The first 10 minutes

**Check that the synthesizer plays**

1. Connect a synthesizer to MIDI OUT, set it to channel 1 and switch SeqH7 on.
2. With a card the last project opens, without one the built-in demo. Press **PLAY** in the top left corner.

**Record your first pattern**

1. **MENU → New empty project**. You get one section of 4 bars and 8 parts.
2. **PARTS**: tap a part. Choose your synthesizer in **OUTPUT**, and in **CHANNEL** the channel it listens to (hold the field to see the list).
3. **PATTERN**: play something on the MIDI keyboard. You should hear the chosen part.
4. **REC**, then **PLAY**. Play after the count-in; the pattern loops, so you can keep adding notes.
5. **REC** ends recording while the music goes on. **UNDO** removes the whole take.
6. **SYSTEM → SAVE AS…**, type a name, **OK**.

**Turn it into a song**

1. **SECTIONS → MENU → New section** adds another section. “Duplicate section” makes a copy you can change.
2. Tap **+ CHAIN** below the table to add the chosen sections in order.
3. **SONG → PLAY** plays the whole song.

## 3. How a song is built

- **Part** – one instrument: output, MIDI channel, sound, volume. Up to 32, shared by the whole song.
- **Pattern** – the notes of one part in one section, 1–64 bars. If it is shorter than the section, it repeats.
- **Section** – all the patterns that play together, for example a verse. It is 1–64 bars long.
- **Fill** – a short transition that plays before a section begins.
- **Chain** – the order of the sections in the song, up to 128 steps.
- **Project** – all of this together, one file on the card.

## 4. Using the screen

![Menu](img/menu.png)

At the bottom are the tabs **PLAY, SECTIONS, PATTERN, SONG, PARTS, SYSTEM**, and **UNDO**, **MENU** and **BACK**.
The right column chooses a view within the tab.

| Gesture | What it does |
|---|---|
| tap | chooses or switches on |
| second tap on the same item | opens it |
| hold (0.6 s) | a menu or a list of values |
| drag a field at the top | changes its value |
| swipe over a list or table | next page or next parts |

- **UNDO** takes back the last 32 changes of the song; hold it to redo. It does not cover MUTE, the tempo in the top bar, the right hand, files or DEVICES.
- **BACK** returns to the screen you came from, and finally to PLAY. It never stops the music.
- **MENU → PANIC** silences everything if a note hangs.
- Almost everything can be changed while the music plays.

**Colours:** cyan = chosen, white = on, green = playing, amber = waiting, violet = fill,
red = recording, deleting or an error.

**Typing names:** tap the **NAME** field. Choose letters on the screen, with the encoder or on a keyboard. **OK** accepts, **CANCEL** keeps the old name.

![Typing a name](img/typing.png)

## 5. PLAY: performing live

![PLAY screen](img/play.png)

The top bar is on every screen: **PLAY/STOP**, position (bar.beat), tempo, name, **SWITCH** and **CLICK**.

- **Section:** tap one and it enters at the next switching point. The amber field tells you what comes next and when. Tap that field to cancel.
- **SWITCH:** **BAR** = change at the next bar, **END** = at the end of the section.
- **FILL** plays the fill of the current section. The letter **F** marks a section that has one.
- **Part:** a tap mutes it (**MUTE**) and brings it back. Several fingers work at once.
- **Tempo:** drag the tempo field up or down, or tap it and turn the encoder.
- **MIXER** in the lower right corner opens the mixer, and **BACK** in the same place returns to PLAY.
- **CLICK** turns the metronome on; hold it to change where it plays: MIDI and headphones, MIDI only, headphones only.
  Choose the synthesizer and the sound in **SYSTEM → METRONOME** ([chapter 8](#metronome-and-count-in)).
- You see 16 sections and 16 parts. Tap the cyan field on the right (**SECTIONS 1–8**, **1–8**) to see the next ones.

While stopped, holding a section or a part opens it for editing.

## 6. Right hand and One Touch

![Right hand on PLAY](img/right-hand-play.png)

The keyboard can play up to four parts at once: **R1–R4** at the bottom of the PLAY screen.

- Tap **+ part** and choose a part. After that, a tap switches it on (white) and off.
- Hold it to choose another part.
- Until you choose one, the keyboard plays the part selected for editing.
- On PATTERN, PARTS and INIT the keyboard plays only the part you edit there.

![Right hand screen](img/right-hand.png)

**RIGHT HAND** opens the settings:

- **OCTAVE** – shift by −3 to +3 octaves.
- **LOW KEY, HIGH KEY** – the key range, for example bass up to B3 and piano from C4. While the field blinks, press a key on the keyboard to set the limit.

**One Touch (OTS 1–4)** remembers the whole right-hand setup: the parts, which of them are on, octaves and ranges.

- Hold an empty OTS to store the current setup. Tap it to recall, also while playing.
- **OTS LINK** on the right hand screen recalls a set together with the section: Main A → OTS 1, Main B → OTS 2 and so on.

## 7. SECTIONS

![SECTIONS screen](img/sections.png)

A row is a section, a column is a part, a cell is a pattern. The **≠** sign means that the pattern does not fit into the section a whole number of times.

- Tap the name of a section on the right to choose it; a second tap shows all of its 32 parts.
- A second tap on a cell with a pattern opens it in PATTERN. On an empty cell it creates a new pattern.
- **MENU**: new section, new fill, duplicate, delete, copy and paste patterns.
- You cannot delete a section that is playing or waiting.

The fields at the top belong to the chosen section:

| Field | Meaning |
|---|---|
| **LENGTH** | length, 1–64 bars |
| **FILL** | which fill plays before the section begins; “+ New fill” makes a new one |
| **TYPE** | section, intro, ending or fill |
| **POSITION** | order in the list |
| **HARMONY**, **CHORD** | whether the section follows the chord, and which chord it was recorded over ([chapter 10](#10-chords-and-harmony)) |

- An **intro** plays once and moves on by itself (the **NEXT** field says where to).
- An **ending** plays once and stops the sequencer.

The **CHAIN** strip below the table is the order of the song: choose a section, tap **+**, choose the next one, tap **+**.

## 8. PATTERN: recording and editing notes

The top right field shows whose pattern this is: the part and the section. A tap moves to the next part.

### Recording

![RECORD view](img/pattern-record.png)

1. Choose a part and a section.
2. **REC**: the red frame blinks, everything is ready.
3. **PLAY**: a count-in, then recording in a loop.
4. **REC** ends recording, **STOP** ends both recording and playing.

While the music plays, REC begins at once, without a count-in.

| Field | Meaning |
|---|---|
| **MODE** | **Overdub** adds notes, **Replace** replaces the old ones, **Step** records step by step without playing |
| **COUNT-IN** | 0, 1 or 2 bars |
| **IN QUANT.** | aligns recorded notes to a grid |
| **LENGTH** | length of the pattern |
| **PUNCH IN, PUNCH OUT** | record only in these bars |
| **VELOCITY** | as played, or a fixed value |
| **CLICK** | metronome: only while recording, always, never |

In **Step** mode every key or chord goes to the cursor position, and the cursor moves on by one grid step.

Controllers, pitch bend and aftertouch are recorded too. Sound changes are not; choose the sound in INIT.

### Metronome and count-in

![METRONOME screen](img/metronome.png)

**SYSTEM → METRONOME** sets where you hear the click. You do it once; it is saved with the project.

1. In **SYNTH** choose the synthesizer, e.g. SD1000. **CHANNEL** 10 is usually the drums.
2. Tap **HEAR THE ACCENT** and **HEAR THE BEAT** to listen. Change the sounds with **ACCENT** and **BEAT**, the volume with **LEVEL**.
3. In **COUNT-IN** choose 1 or 2 bars. Then press **REC** in PATTERN, and **PLAY** after it.

- **OUTPUT**: the synthesizer and the headphones of the board, or only one of them.
- The count-in always clicks, even when **CLICK** is off.

### ROLL: notes

![ROLL view](img/pattern-roll.png)

- The first tap places the cursor or chooses a note, the second adds a note or removes it.
- The fields at the top change the chosen note: pitch, position, length, velocity.
- Draw velocities with a finger on the **VELOC.** strip.
- **Several notes at once:** hold a finger on the notes and drag a frame. The fields then change all the chosen notes.
- Adding notes with a finger is easiest with **VIEW** at 1 bar.
- **QUANTIZE** aligns the notes only during playback; the recording stays as it was.

### STEPS: drums

![STEPS view](img/pattern-steps.png)

Parts on channel 10 open in this view.

- The large fields are the steps of the chosen drum: a tap adds or removes a hit, a drag changes its velocity, holding makes an accent.
- Tap the name of a drum to choose and hear it.
- **SWING** delays every other note; 66% is a triplet feel.

### LIST: exact values

![LIST view](img/pattern-list.png)

All the events of the pattern in order: notes, CC, program, pitch bend, aftertouch. Tap a cell and change it with the **−** and **+** buttons
or with the field at the top. **FILTER** shows one kind of event. Hold a row for “Insert event” and “Delete event”.

### JOB: operations on bars

![JOB view](img/pattern-job.png)

Choose an operation and the bars **FROM** and **TO**, then press **EXECUTE**. One UNDO takes all of it back.

| Operation | What it does |
|---|---|
| QUANTIZE | aligns the notes for good |
| HUMANIZE | adds random variation |
| TRANSPOSE | shifts by semitones |
| VELOCITY, GATE TIME | changes velocities, note lengths |
| COPY, INSERT, DELETE | copies, inserts, cuts out bars |
| SHIFT | moves everything in time |
| CLEAR | empties the bars |
| CRESCENDO | changes velocity gradually |
| EXTRACT | moves notes to another part, for example the snare on its own |

After COPY and INSERT check the length of the section: a pattern longer than the section plays only up to its end.

## 9. PARTS: parts, mixer and sounds

### PARTS

![PARTS screen](img/parts.png)

**NEW PART** adds a part, **DELETE PART** removes it together with its patterns.

| Field | Meaning |
|---|---|
| **OUTPUT** | the synthesizer; red = not connected now |
| **CHANNEL** | MIDI channel 1–16; the list shows who already uses it |
| **VOLUME**, **PAN** | “—” = SeqH7 sends nothing and the instrument keeps its own setting |
| **TRANSP.** | transposition in semitones; leave 0 for drums |
| **MUTE** | silences the part |

> **Important:** changing OUTPUT does not change the channel. If the synthesizer listens to one channel only, set that one in CHANNEL too.

**SEND INIT** sends the settings again, for example when the synthesizer was switched on later.

### MIXER

![MIXER screen](img/mixer.png)

- Drag a **fader** from anywhere in its column, with several fingers if you like.
- The **upper row** is PAN, REVERB or CHORUS; the button below HARMONY changes it.
- The faders and the upper row show what plays now, also when the song has changed the value.
- **LOCK**: only you change the volume, the song no longer does. It does not affect PAN, REVERB and CHORUS.
- **INIT** below a fader opens the sound of that part; **BACK** returns to the mixer.
- **MUTE / SOLO**: the MUTE button in the right column turns the eight MUTE keys into SOLO keys. In SOLO only the chosen parts are heard. Going back to MUTE ends SOLO.
- **RESET** gives the chosen part the usual values.

Parts on the same output and channel share one volume.

### INIT: the sound

![INIT screen](img/init.png)

1. Choose a sound list in **LIST**: **GM**, **GS** (Roland), **XG** (Yamaha) or **SD1000** (Ketron).
2. Tap a group on the left and a sound on the right. The synthesizer changes at once.

- **NO SOUND**: SeqH7 sends no sound and the synthesizer keeps its own.
- In GM, GS and SD1000 the drum kits play only on channel 10.
- Your own lists: copy `.ins` files (Cakewalk / SONAR) to the `/seqh7` folder on the card.

## 10. Chords and harmony

Patterns can follow a chord that you play with your left hand or one that is stored in the song. Three things have to be set.

**1. Where the chords come from: SYSTEM → INPUTS**

![INPUTS screen](img/inputs.png)

- Switch **CHORDS** on for your keyboard.
- **LOW KEY, HIGH KEY** – the keys the chord is read from.
- **KEYS**: **silent** = these keys only choose the chord, **play** = they sound as well.
- **FINGERS** – how you play the chords:

| Way | What to press |
|---|---|
| **single** | one key = major; with a black key to its left minor; with a white key to its left 7; with both m7 |
| **fingered** | all the notes of the chord, in any inversion |
| **multi** | either of the two above |
| **on bass** | like fingered, and the lowest key is the bass (C/E) |
| **full** | chords from the whole keyboard |

**Recording with the whole keyboard:** the **C** key or a pad with the function **CHORDS** (SYSTEM → MAPPING) switches the chord zone off.
All keys then play and are recorded, and the patterns play as they were recorded. Press it again to bring the chords back.

**2. How the parts follow the chord: PARTS → HARMONY**

![HARMONY screen](img/harmony.png)

- **USUAL RULES** gives the parts their usual rules: bass, chords, melody. Drums stay without a rule.
- **FOLLOW** turns harmony on in the sections.
- To change the rule of one part, tap its row a second time:

| Rule | What it does |
|---|---|
| off | plays as recorded |
| root | moves everything by the root of the chord |
| melody | fits the melody to the scale of the chord |
| chord | takes the nearest notes of the chord |
| bass | like melody, with the bass of chords such as C/E |

- **HIGH ROOT**, **LOW NOTE** and **HIGH NOTE** keep the part from going too high or too low.
- **HELD NOTE** says what happens to a note that is sounding when the chord changes.

**3. Which chord the patterns were recorded over: SECTIONS → CHORD**

Without the right CHORD the harmony hits wrong notes. It is CMaj7 at first.

The chord stays after you release the keys. While the music plays it takes effect on the nearest beat. Its name is shown in the top bar.

## 11. SONG: the whole song

### CHAIN: the order

![CHAIN screen](img/song-chain.png)

- **ADD** inserts the section chosen on the SECTIONS screen. **REPEAT** says how many times it plays.
- **PLAY** on the SONG screens plays the song from the chosen step. On other screens PLAY plays sections.
- A second tap on a step while playing jumps to it.
- **AT END**: **Stop** or **Loop** after the last step.
- Choosing a section on PLAY takes over; STOP and then PLAY on the SONG screen returns to the song.

### TRACKS: what plays in each bar

![TRACKS screen](img/song-tracks.png)

An overview of the song. A second tap on a bar opens its pattern. Hold and drag to choose bars, and **JOB** opens them in the JOB view.

### CONTROL: tempo and sounds within the song

![CONTROL screen](img/song-control.png)

- **TEMPO** – tempo changes: choose a bar, **ADD**, set the tempo.
- **INIT** – changes of a part's sound, volume, pan and effects.

A change holds until the next one and moves together with its step.

### CHORDS: the chords of the song

![CHORDS screen](img/song-chords.png)

- **ADD** inserts a chord at the chosen place; tapping the chosen chord opens a list.
- **REC while stopped:** play the chords one after another, the cursor moves on by **STEP** by itself.
- **REC while playing:** the chords land where you play them.
- **N.C.** = no chord, the patterns play as recorded.

You hear the chords only in sections with harmony switched on ([chapter 10](#10-chords-and-harmony)).

## 12. Projects and the SD card

![FILES screen](img/files.png)

The **SYSTEM → FILES** screen:

| Button | What it does |
|---|---|
| **OPEN** | opens a project; asks first if something plays or there are unsaved changes |
| **SAVE** | saves the open project; the previous version stays as `.bak` |
| **SAVE AS…** | saves under a new name |
| **NEW** | an empty project |
| **RENAME…**, **COPY**, **DELETE…** | act on the project chosen in the list |
| **IMPORT…** | MIDI files, pressed again Yamaha styles, a third time the projects again; it begins with the list shown last |

> Changes are not saved automatically. Press **SAVE** before you switch off.

The folders on the card are created automatically:

| Folder | Contents |
|---|---|
| `/seqh7/projects` | projects |
| `/seqh7/midi` | MIDI files to import |
| `/seqh7/ymstyle` | Yamaha styles to import |
| `/seqh7` | `.ins` sound lists and device settings |

You can create **subfolders** in the first three on a computer. A second tap in the list opens one, and “..” or BACK goes up.
SAVE stores a project where it was opened from. A new file goes to the folder shown on the screen.

Removing the card does not interrupt the music.

## 13. Importing MIDI files and Yamaha styles

![Files to import](img/import-files.png)

1. Copy the files to the card: `.mid` to `/seqh7/midi`, styles (`.sty`, `.prs` and similar) to `/seqh7/ymstyle`.
2. **SYSTEM → FILES → IMPORT…**, choose a file, **LOOK IN**.

![IMPORT screen](img/import.png)

3. Choose the synthesizer in **OUTPUT**. Tap the tiles of parts you do not want.
4. **IMPORT** makes a new project. It appears on the card only after SAVE.

**MIDI files:** **SPLIT** divides the song into sections; “auto” uses the markers in the file or looks for repetitions. After the import PLAY plays the whole song.
Meter changes are not supported.

**Yamaha styles:** you get Intro, Main, Ending and Fill sections, harmony rules and One Touch sets.
To make the style follow your left hand, switch chords on in **SYSTEM → INPUTS**.
**SOUNDS**: “GM” for ordinary synthesizers, “Yamaha” for Yamaha instruments, “no” sends no sounds.

## 14. Synthesizers: DEVICES

![DEVICES screen](img/devices.png)

Every connected USB device appears by itself and can be chosen in **PARTS → OUTPUT**.

**Your own instrument** (**+ NEW INSTRUMENT**) combines several devices or fixes a channel. It has up to 6 zones, each with its own output, channel, key range and transposition.

Examples:

- *A synthesizer on one channel:* a zone with **CHANNEL** = the channel of the synthesizer. Any part sent to this instrument will play, whatever its own channel is.
- *Drums from two devices:* zone 1 with the low keys on one, zone 2 with the high keys on the other.
- *Two synthesizers in unison:* two zones with the full range.

**MIDI CLOCK** turns on clock, Start and Stop for an output. At first only OUT-A has it. Switch it on for drum machines that should run in time.

SeqH7 remembers devices and returns to them when they are connected again. To remove a device you no longer have, use **MENU → Delete instrument**.

## 15. Controllers and MIDI learn

![MAPPING screen](img/mapping.png)

**SYSTEM → MAPPING** assigns pads and buttons to 49 functions: sections, transport, fill, mute, right hand, One Touch, chords.

1. Tap a function, for example **SECTION 1**.
2. **LEARN**: the field turns amber.
3. Press the pads one after another; each gets the next function. **STOP LEARNING** ends it.

A learned pad no longer plays notes. Knobs and faders cannot be learned. The assignments are shared by all projects.

The **Korg nanoKONTROL** works without learning:

| Function | nanoKONTROL2 | nanoKONTROL (1st) |
|---|---|---|
| sections 1–8 | S | upper buttons 1–8 |
| mute 1–8 (on MIXER also solo) | M | lower buttons 1–8 |
| choose a part | R | – |
| part volume (step velocity on PATTERN) | faders | faders 1–8 |
| pan on PLAY, fields at the top on other screens | knobs | knobs 1–8 |
| next sections / parts | MARKER ◀ ▶ / TRACK ◀ ▶ | upper 9 / lower 9 |
| tempo | SET + knob 8 | knob 9 |

A fader has to “catch” the value: the volume moves only after the fader has passed the current value. The triangle in the mixer shows where the fader is.

**M-Audio Oxygen Pro Mini**: PLAY, STOP, RECORD, `<<`, `>>` and LOOP work at once; assign the pads in MAPPING.

## 16. Computer keyboard

| Key | Function |
|---|---|
| Space | start / stop |
| Ctrl+Space | PANIC |
| F1–F8, F9 / F10 | sections, previous / next 8 |
| F11 | fill |
| 1–8, 9 / 0 | mute parts, previous / next 8 |
| ↑ ↓ (PLAY) | tempo; Shift ×10, Ctrl 0.01 |
| R | recording |
| T, K, L | SWITCH, metronome, metronome outputs |
| C | chord zone: off, on |
| Shift+1–4, Shift+5–8 | R1–R4, One Touch 1–4 |
| Ctrl+S, Ctrl+Z, Ctrl+Y | save, undo, redo |
| Ctrl+C, Ctrl+X, Ctrl+V | copy, cut, paste a pattern (SECTIONS) |
| F12, Ctrl+1–6 | PLAY, tabs 1–6 |
| X, I | mixer, sound (INIT) of the chosen part |
| M, Esc | menu, back |
| arrows, Enter, Insert, Delete | choose, open, add, delete |
| `[` `]`, `+` `−` | which field, change its value |

The strip at the bottom of the screen shows the keys for the current screen.

## 17. Encoder

An encoder with a push button controls the whole screen without touching it.

- **Turn** to choose, **press** to enter or execute, **hold** to go back.
- First choose an area of the screen, then a place within it. On a field with a value, press and turn; turning fast changes it faster.
- **The fastest way:** tap and turn at once. A field, the tempo or a fader changes; from a file, a part or a cell you go to the next one.
- The strip at the bottom says what the encoder does now.

## 18. Troubleshooting

**The keyboard plays the synthesizer, but a part of the section is silent.**
Usually the part has a different channel from the one the synthesizer listens to. Check **PARTS → CHANNEL**, or make your own instrument with a fixed channel ([chapter 14](#14-synthesizers-devices)).

**A part does not play at all.** Check in this order:

1. Is it muted (**MUTE**), or is another part on **SOLO** (“NO SOLO” is shown)?
2. Is OUTPUT red, meaning not connected?
3. Does the activity bar in the mixer move? If so, SeqH7 sends the notes, and the cause is in the synthesizer or the cable.
4. Does it have a pattern in this section (SECTIONS screen)?

**You cannot hear the metronome or the count-in.** In **SYSTEM → METRONOME** choose a synthesizer that is plugged in as **SYNTH**. A red name means it is not plugged in.

**A note hangs.** **MENU → PANIC** or Ctrl+Space.

**The synthesizer has the wrong sound.** **PARTS → SEND INIT**. If that does not help, choose another list in INIT, or **NO SOUND**.

**The volume changes by itself.** The song controls it. Switch **LOCK** on in the mixer.

**A drum machine starts by itself.** It receives Start from SeqH7. Switch its **MIDI CLOCK** off in DEVICES.

**A drum machine does not stay in time.** Switch **MIDI CLOCK** on for its output and set the machine to external clock.

**The harmony plays wrong notes.** Check the **CHORD** of the section: it must be the chord the patterns were recorded over.

**The left-hand keys make no sound.** In INPUTS the **KEYS** field is set to “silent”.

**A USB device does not work or disappears.** Use a hub with its own power supply and plug the device in again. **SYSTEM → INFO** shows how many devices SeqH7 sees.

**A hardware fader does nothing.** Move it past the current value and it will “catch” it.

When you report a problem, give the version from **SYSTEM → INFO**, what was playing, on which output and channel, and take a photo of the screen.

![INFO screen](img/info.png)

## 19. Limits

Fields that say “Coming soon” do not work yet. Version 1.0 will not have: SysEx, EXPRESSION and arbitrary CCs as part settings,
meter changes within a song, export to a MIDI file, MIDI learn for knobs, or copying only the chosen notes.

| | Maximum |
|---|---|
| parts | 32 |
| sections including fills | 64 |
| length of a pattern and a section | 64 bars |
| chain steps | 128, each up to 99 repeats |
| tempo changes / INIT changes / chords in a song | 128 / 128 / 512 |
| instruments in DEVICES | 64, up to 6 zones each |
| USB MIDI devices at once | 8 |
