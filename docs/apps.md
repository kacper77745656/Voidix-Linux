# Application notes

## Shortcuts

- In Writer, apply a heading with one click or Ctrl+Alt+1, 2 or 3. Under Review, jump between headings. Try Ctrl+H to replace text.
- In Spreadsheet, select a range and use Insert for a chart or Formulas for AutoSum. Ctrl+F searches visible rows, including formulas and their results. Enter advances, Shift+Enter goes back and Escape closes Find. Ctrl+G goes directly to a cell or range.
- In Database, use Create to make a table, Design to set field types and defaults, and Form to enter records. Save applies a valid design and saves the file. View lets you return to all records after filtering.
- In all three, File has New, Open, Save as and export. Ctrl+S saves, Ctrl+Shift+S saves a copy under a new name, Ctrl+Z undoes, Ctrl+Y or Ctrl+Shift+Z redoes and Ctrl+W closes with the app's normal unsaved-change check.
- In Files, select several items to see the selection count. In Activity, click a column twice to reverse its order, or use F5 to refresh. In Terminal, Ctrl+Shift+T opens a tab, Ctrl+Tab cycles tabs and Ctrl+Shift+W ends the current session immediately.
- In Screen Recorder (Snipping until m66), choose a delay before selecting the capture mode. Escape cancels a countdown or selection. In either viewer, F fits the document and 1 shows actual size. Space and Shift+Space step through a PDF.

## Screen Recorder

Three pages share the top choice: **Screenshot**, **Record screen** and **Audio Recorder**. The choice is locked while a
capture or recording runs.

**Record screen** shows the screen's mode, for example 2880 × 1800 · 120 Hz, and records the whole screen at that size and
rate. The graphics chip's own encoder makes H.264 (High profile, fixed quality, a full picture every two seconds). Our own code
writes the headers and the MP4 file. A still screen costs almost nothing: the compositor sends a picture only when something
changes, and the file keeps each picture's real time. Power Saver halves the rate above 75 Hz. The sound playing goes into
the same file as lossless FLAC. Turn off **Record the sound playing** for a silent video and **Show the pointer** to hide it.
Files go to Gallery/Videos/Recordings.

**Audio Recorder** saves the desktop mix as uncompressed 48 kHz stereo WAV in
Gallery/Audio/Recordings. Choose 16-bit, 24-bit (default) or 32-bit PCM before recording. Files over
4 GiB use RF64. The recorder captures the high-precision mix without further compression. The player
may already have decoded, resampled or adjusted the source. Device volume and mute have no effect
on the file. The microphone is unused.

For a study clip, pause other apps and leave the video player unmuted at full volume. Set a comfortable
speaker volume. Start recording, play the passage and look for **Receiving sound**. You can minimize
the recorder while it runs. Keep the desktop unlocked. Stop saves the file and warns if the entire
clip was silent or the recorder dropped audio.

Stopping, closing the window, Ctrl+W or the session ending finishes and keeps the file. If the sound service goes away during
a video, the rest of its sound track is silence.

## V-Music

Choose **Add music** (Ctrl+O) to add a file or all supported files in Downloads. You can also drop
songs from Files into the library. Files copies tracks outside Downloads there for sandbox access.
Keep those copies in place. MP3, FLAC and Ogg Opus open in V-Music. For WAV, use **Open with** or
drop it on V-Music. The library uses filenames as song titles and accepts mono and stereo recordings.

Click a song to play it. Space pauses or resumes. Left and Right step through the current view.
Drag or click the time bar to seek. The record spins during playback unless animations are off.
Playback advances to the next matching track and stops at the end. Closing the window stops playback.

Choose **Playlists → New playlist** (Ctrl+N), enter a name, then use **Add** to select library songs.
Click a song again to remove it from that playlist. You can also use the three dots by a song to
change its playlists. **Rename** and **Delete** manage the open playlist. Playlists follow library order.
Removing a song from the library also removes its playlist entries. The audio file stays on disk.

Click a star in the library or below the record to rate a song. Click its current rating to clear it.
Keys 1–5 rate the current song and 0 clears it. The filters show exactly the chosen star count, or
**All** includes unrated tracks too. The private library stores up to 16,384 paths and 64 playlists.
It saves automatically, leaving embedded tags untouched.

## V-Media

**Open file** (Ctrl+O) lists PCM WAVs and .vmedia projects in Downloads. Files also opens
recordings from Gallery and copies them into Downloads for the sandbox. **Add** starts a
song with an audio file, microphone recording, beat creator or software instrument.

### Arrangement and recording

- Use **+ Add**, Ctrl+O or a WAV drop to add audio at the cursor. The first file sets the
  project rate, channel count and export depth. Add up to eight tracks at that rate. A mono
  project mixes stereo inputs down to mono. A song starting with an instrument uses stereo
  48 kHz, 24-bit PCM. The arrangement fits up to eight rows.
  Scroll over the timeline or use **More** to reach hidden tracks. Click a track name to
  select it. Each header has mute (M), solo (S) and a level slider. Collapse the active
  bottom panel to see more rows. The Add menu is also available in a spare row.
- A single waveform shows the peak range of both channels. Click to place the cursor, drag
  to select and use **Zoom** to enlarge a selection. F fits the arrangement. Left and Right
  move one frame. Shift+Left and Shift+Right adjust the selection end. Esc clears the range.
- Select **Cut** (C), hover over a region to preview the split and click to cut it. Esc
  exits the tool. Ctrl+B splits at the playhead. Drag a clip header to move it, or drag an end dot
  inwards to fade that edge. **Duplicate** (Ctrl+D) inserts a copy after the range. **Crossfade**
  overlaps the nearest adjacent pair by up to 20 ms. **Trim** (Ctrl+T) keeps the selection.
  Delete closes the gap on the selected track. Edits leave the original recordings untouched.
  Ctrl+Z undoes, Ctrl+Shift+Z or Ctrl+Y redoes. The limits are 128 clips and 128 undo steps.
- Space starts or stops preview. **Loop** repeats the selection or the range from the cursor
  to the end. Each pass starts with fresh effect buffers. The playhead follows submitted
  audio and can run ahead of the speakers. Click the current lower tab to collapse or expand.
- Enable the system mic switch before choosing **Voice recording** in Add or pressing
  the transport's red record button. Recording adds a stereo
  16-bit take at the cursor. Existing tracks play at source speed without master effects.
  Headphones help keep the backing out of the mic. Press Stop or Space to finish. The system
  mic switch ends capture too. V-Media stays sandboxed and has no system mix capture access.
  Keep the project open until the take is saved. Hardware timing and latency need verification.

### Mixer and patterns

The **Mixer** controls the selected track or the legacy shared pattern. Set level, pan,
mute, solo and a shared 250 ms delay send. Clip gain applies to the clip at the cursor.
Keep headroom on each strip. The mix is limited to the project PCM range before master effects.
During playback the output meter turns red near full scale.

Choose **Beat creator** in Add for an independent kick, snare and hat track. Choose Piano,
Bass, Organ or Synth for an independent melodic track. Select its name to open the matching
editor below the arrangement. The piano roll shows one octave at a time and the octave
control transposes the track. Select the instrument name to cycle through the four sounds.
Click a cell to toggle a sixteenth note. Notes in the same column play together. Choose
pattern A–D to edit, then click a numbered bar to assign it. Bars sharing a letter play the
same pattern. The eight bars repeat within the track's regions. A new instrument region
extends to the current song end, or eight bars when starting at the end or in an empty song.
The tempo ranges from 40 to 240 BPM. Tempo changes grid timing and synthesized notes while
WAV clips keep their position in seconds. Existing projects retain their shared pattern,
accessible through the Beats or Piano roll tabs on an audio track.
**Automation** sets 16 repeating volume points for the selected track or pattern. Levels
interpolate between points. Patterns, mixer levels and automation can change during playback.

### Master effects

Select **Effects** to adjust the full mix. A time selection limits preview. Click a parameter
value while stopped to type an exact integer. Use **On/Off** to bypass the selected group.
The arrows move a group in the signal chain. Timing always comes first. **Bypass** skips all
master effects in preview and export. **Reset** restores master defaults.

- **Timing** changes speed from 50% to 200%, pitch by ±12 semitones and fine tuning by ±99
  cents. Click **Independent** to link speed and pitch like tape. Stop playback before
  changing timing. Processing supports input rates from 8 to 192 kHz.
- **Comp** adjusts linked compression threshold, ratio, attack and release.
- **EQ** has two modes. **Regular** adjusts bass, mid and treble. Centre moves both
  crossover frequencies together. **Advanced** offers ±12 dB at 63, 125, 250, 500,
  1000, 2000, 4000 and 8000 Hz. Bands at or above half the sample rate are inactive.
  Switching modes preserves both sets of values. Only the selected mode affects the mix.
  Projects using Advanced settings require m78 or later. Older projects open in Regular.
- **Mix** adjusts master gain, stereo balance and fades at the edges of the arrangement.
- **Space** controls reverb mix, decay, delay time and echo level.

### Saving

**Save song** (Ctrl+Shift+S) writes a self-contained .vmedia file to Downloads. It includes
the **complete recordings, including muted and trimmed material**, current clips, effects,
patterns and automation. Independent instrument tracks use VMP3 and store their notes
and sounds without a recording payload. VMP1 and VMP2 projects remain compatible.
The undo stack is session-only. Use a new name for each version.
Keep source files available until the save finishes. Reopen the project in an empty window.

**Export WAV** (Ctrl+S) renders the whole arrangement for listening or sharing. The timeline
uses source time and Length shows processed duration. With reverb or echo active, **Tail**
can extend the render by two seconds. Unprocessed cuts preserve PCM samples. The app supports
16-, 24- and 32-bit integer PCM, RIFF and RF64. Export rebuilds the WAV header without metadata.
A WAV export does not save editable project state.

## Writer

Open an existing document and choose **Insert**. Start a 2 × 2 or 3 × 3 table.
Tab and Shift+Tab move between cells. Tab in the last cell adds a row. Enter in the
last cell moves out of the table. Up and Down move vertically within a column.
Use **Add row** and **Delete row** from inside the table.

**Picture** opens Files for PNG and baseline JPEG. Writer embeds a copy. Moving the
original file later is safe. The picture follows the text and fits the available width,
up to 420 logical pixels high. The editor currently has no resize handles or text wrap
around pictures. A document can hold 64 image files totalling 24 MiB. The editor keeps
the original bytes available for undo until the document closes. Saving and reopening
reclaims the space from deleted pictures.

Writer flows text across A4 pages with one-inch margins. **Ctrl+Enter** starts a page
outside a table. In a window narrower than the text area, Writer wraps to fit. For a
better idea of the exported layout, maximise the window. Word may lay out text
differently, especially when Inter is missing.

Save the editable original as **.vxd**. Documents with tables, pictures or manual page
breaks use VXD2 and require m61 or newer. Other documents still save as VXD1. Plain
text turns tables into tab-separated cells and replaces each picture with [Image].
**File → Export to Word** writes editable Word tables, inline media and page breaks.
Writer cannot read .docx files yet.

## Settings

Use **Ctrl+F** or click the sidebar field. Try *opacity*, *wallpaper*, *microphone*,
*flight mode* or *sleep after*. Click a result or use the arrow keys and Enter. Settings
opens the matching tab, scrolls into view and marks the control. Escape clears the search.

## Implementation and tests

The document model stores a row as consecutive single-paragraph cells. Editing across
cell boundaries can turn an incomplete row into text. A page break is a paragraph flag.
VXD2 adds layout records, numbered binary image records and inline references. The
exporter builds a Word table and a media relationship for each referenced picture.
Decoding runs in a short-lived child process. Settings searches a static list and uses
the controls' drawn positions to account for expanded sections.

Run `sh tests/writer/rich.sh` for file and Word package checks. After the headless build,
run `sh tests/vcomp-headless/writer-settings.sh` for both apps and `sh tests/writer/open-pick.sh`
for the normal Open workflow. All three use temporary files.
