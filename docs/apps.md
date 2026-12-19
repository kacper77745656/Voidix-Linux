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

From Files, open a WAV in **Gallery → Audio → Recordings** or drop it on an empty V-Media window.
Files copies recordings outside Downloads into Downloads for the sandbox. **Open WAV** (Ctrl+O)
lists WAV files in Downloads. Each window edits one file. Keep the source available until export.

Drag across the waveform to select a range. Click to place the cursor. Left and Right move one frame,
and Shift+Left or Shift+Right adjusts the selection end. Space previews the selection or plays from
the cursor. Space again stops. The cursor follows frames sent to the audio device, which can be ahead
of what you hear. Esc clears a selection when stopped. **Zoom selection** enlarges the range and F fits
the entire edit. **Trim** (Ctrl+T) keeps the selected frames. Delete removes them. Ctrl+Z undoes,
Ctrl+Shift+Z or Ctrl+Y redoes. A window holds up to 128 edits.

The timeline shows source time. The **Length** display shows the processed duration.
Stereo files share one waveform. The controls apply to the entire track, even when previewing
a selection. **Loop** repeats the preview range. Each repeat starts with fresh effect buffers.

- **Timing** changes speed from 50% to 200%, pitch by up to an octave and fine tuning by up to
  99 cents. Press **Independent** to link speed and pitch like tape. Stop playback before
  adjusting timing. Timing processing supports 8–192 kHz input.
- **Mix** adjusts gain, stereo balance and fades at the beginning and end of the track.
- **EQ** adjusts bass, mids and treble. Centre moves the two crossover frequencies together.
- **Space** controls reverb mix and decay, delay time and echo level.
- **Comp** controls threshold, ratio, attack and release. A 1 to 1 ratio disables compression.

Adjust Mix, EQ, Space and Comp during playback. Stop to switch **Bypass** for dry preview
and export. **Reset** restores all track controls. Ctrl+Z undoes a slider adjustment.
Allow headroom when boosting levels. Peaks above full scale are clipped.

**Export WAV** (Ctrl+S) writes the entire edit to a new name in Downloads. To export only a passage,
trim first. With neutral controls, V-Media copies the original interleaved audio bytes. Processing
keeps the source channel count, sample rate and 16-, 24- or 32-bit PCM format. Effects end at the
track boundary. The app reads RIFF and recorder RF64 files and writes RF64 when needed.
It rebuilds the WAV header and omits metadata. Hard cuts can click at discontinuities.
Export creates a rendered WAV. Reopening it does not restore the controls or undo history.
Video and compressed audio are outside this first version.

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
