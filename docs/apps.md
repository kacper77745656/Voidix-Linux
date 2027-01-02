# Application notes

## Shortcuts

- In Writer, apply a heading with one click or Ctrl+Alt+1, 2 or 3. Under Review, jump between headings. Try Ctrl+H to replace text.
- In Spreadsheet, select a range and use Insert for a chart or Formulas for AutoSum. Ctrl+F searches visible rows, including formulas and their results. Enter advances, Shift+Enter goes back and Escape closes Find. Ctrl+G goes directly to a cell or range.
- In Database, use Create to make a table, Design to set field types and defaults, and Form to enter records. Save applies a valid design and saves the file. View lets you return to all records after filtering.
- In all three, File has New, Open, Save as and export. Ctrl+S saves, Ctrl+Shift+S saves a copy under a new name, Ctrl+Z undoes, Ctrl+Y or Ctrl+Shift+Z redoes and Ctrl+W closes with the app's normal unsaved-change check.
- Shut down and Restart ask first while a document or a V-Media project has unsaved changes. Save first goes through them one by one. Pressing the power button a second time shuts down without saving.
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

### 1. Library layout

Use **+ Add music** in the sidebar or Settings. Choose two songs in Downloads
with different album and artist tags. Files can also drop songs into V-Music.
Keep the copies in Downloads for sandbox access. Use the sidebar icon next to
the page's name to hide and show the library. In half a screen the library starts
hidden, the artist moves under the title and the player keeps all its buttons.

Search by title, artist, album or genre. Each word counts by itself and accents
do not matter. Click the name of a column to sort by it and again to turn the
order around. Open **Albums** and **Artists**, click a cover and check the
results. An album opens in track order, an artist by album. Right-click a cover
to play or queue all of it. In Songs, hover over Rating, give one track four
stars and the other five. **Top rated** includes both and **Favourites** shows
the five-star song. Click a rating again to clear it. The filter sets a minimum.
Double-click a song to play. Click the cover at bottom left for Now Playing and
the title beside it to find the song in the list.
Check that the label turns with the record and the arm lifts when paused.

### 2. Library and playback

In **+ Add music**, open a subfolder and choose **Import and watch**. Add a
supported file to the folder while V-Music is running. Check Recently added.
The watcher uses filesystem events and scans saved folders again at startup.
Settings can stop all watches. The library holds 16,384 songs and 64 playlists.
A folder can also be dropped on the list. Songs show at once and their tags fill
in while you go on. **Look for them** in Settings counts the songs whose files are
gone and then offers to remove them.
It reads the older library and saves changes separately in the app's private home.

Right-click a song in a watched folder, choose **Remove from library** and start V-Music again. The song stays away and
its file stays in the folder. **+ Add music**, dropping it on the list or opening it from Files brings it back. **Import
folder** and **Import and watch** bring back every removed song of that folder. A new file with the same name is a new song.

Try mono or stereo WAV, FLAC, MP3, Ogg Opus, Ogg Vorbis, AAC or M4A with AAC
or ALAC. For WAV use Open with or drop it from Files. Embedded artwork uses the
Voidix PNG and JPEG readers.

Songs saved by V-Media (`.vmedia`) play as they are, without an export: V-Music mixes them while they play, with their
effects, and only reads the file. They are found in watched folders, and **+ Add music**, Open with and dropping them from
Files work too. A double-click in Files still opens them in V-Media. When you save the song again in V-Media, V-Music plays
the new version. **Edit info** keeps the title, artist, album and cover of such a song in V-Music. Songs that V-Media saved
before 0.135 may be closed to other apps: drag them from Files onto V-Music once.

Right-click a song and choose **Edit info**.
Change a title, artist, album or artwork path, save and reopen. Use a path
visible inside the sandbox such as `/home/app/Downloads/cover.jpg`. **Save to file** writes the changes
to the audio file. Leave the artwork path blank to keep the current image. **Show in folder** opens the folder in V-Music.

**Play** and **Shuffle** above a list play all of it. Right-click a playlist in the sidebar to play, shuffle, queue,
rename or delete it. In Albums, Artists and Genres a play button shows on the cover under the pointer.

Right-click a song and choose **Add to playlist or album**, then **New playlist**.
Enter a name and press Enter. Use **Add** in the playlist to toggle membership.
Shift-click and Ctrl-click choose several songs. Drag them onto a playlist or the
open queue, or right-click for the same menu. Delete takes them out of the open
playlist. Right-click two songs and try **Play next** and **Add to queue**. Open
Queue, drag a row above another and check Next. Click a row to play it now and
its cross to take it out. Clear empties the explicit queue.
Playback then follows the current playing order. Right-click **Remove from
library** to forget a song and its memberships. The recording stays on disk.

For a gapless check, play two consecutive tracks with matching sample rate
and channel count. Set crossfade to zero, then try a one-second overlap in
Settings. The overlap is limited to half the outgoing track. Changing output
format reopens the device. During a crossfade both songs together stay as loud as each alone.

**Even volume** in Settings brings songs to about the same loudness (-14 LUFS). It uses the ReplayGain or R128 gain in a
file. V-Music measures songs without one itself, once and only while the switch is on. Songs from V-Media keep their level.

### Albums of your own

Open **Albums** and choose **New album**. Give it a name, then **Add songs**. Your albums come first on the page, with a
small mark on the cover. Drag songs up and down for their order. **Cover** picks a PNG or JPEG. V-Music keeps a copy of it.

A song can sound different in such an album, without a change to its file or to the rest of the library. Click
**Normal** in the column **Sound here**, or right-click the song and choose **Edit sound**. The song plays and the panel
for speed, pitch, reverb, bass and stereo opens. The equalizer button beside it has the song's own equalizer. Both start with
the sound you have now. The switch at the top of the panels changes between this sound and your normal one. Your normal sound
comes back with the next song. **Copy sound** and **Paste sound** in the song's menu give it to other songs of your albums.
To check: give a song 0.85x in an album, play it there, and then from Songs at its normal speed.

### Listening

**Listening** in the sidebar shows how long you listened in minutes, hours and days, and how often, for a week, a month, a
year or all time. The arrows go back to earlier ones. Point at a column for its day. **Most played** counts the plays of each
song in that time, **History** lists every song with its time of day. Double-click a song there to play it.

A song counts as played after 30 seconds, or half of a short one. The time is what you really heard, also of songs you
skipped after five seconds or more. Plays from before m117 count only under All time, and have no time. The history is a
file on this computer and goes nowhere. **Delete history** in Settings removes it, with all play counts.

### 3. Audio tools

Open **EQ → Simple** while playing. Adjust Bass, Mid or Treble by up to
12 dB in either direction. Lower Preamp if boosts cause distortion. Double-click
a slider to reset it. Graphic adds ten bands. Parametric adds up to eight
more bands, with mouse wheel control of Q. The three views work together.
Use Bypass EQ to compare, Save mine to store the settings and Load mine to
restore them.

Under **Speed & pitch**, select Independent. Try 0.75× speed on a sustained
note. Return to 1×, change Pitch to +3 semitones and toggle **VoidEngine**.
Off selects Normal. A saved High Quality preset now selects VoidEngine.
Compare a vocal phrase with Keep formants on and off. Vinyl links speed and
pitch. Scroll for reverb, bass, stereo width and mono.
Set A during playback, wait a few seconds, set B and listen for repetition.
Choose Clear loop. In Settings select 15 min and check playback pauses at the
deadline. Off cancels the timer.

### 4. Controls and lyrics

Space toggles playback, arrows seek five seconds, Ctrl+arrows change tracks,
Ctrl+F focuses search and +/− change volume. Keys 1–5 rate the current song
and 0 clears its rating. Ctrl+O opens Downloads and Ctrl+N creates a playlist.
Up, Down, Page Up, Page Down, Home and End move in the list, with Shift they choose
a range, Ctrl+A chooses all and Enter plays. Scroll over the volume to change it.
Previous goes to the start of a song first. The song, its place, the volume,
shuffle, repeat, crossfade and Even volume are there again at the next start.
Try media keys while focused. Resize below 850 logical pixels wide or 500 high
for compact controls. Restore the larger size to browse again.

Put `Song.lrc` beside `Song.wav` with lines such as `[00:01.00]First line`
and `[00:04.00]Second line`. Start the song, open Now Playing and seek past
four seconds. Check the second line and toggle Spectrum. Play a second song,
then check Recently played and sort Songs by plays.

## V-Media

**+ Add** opens an instrument and recording chooser below the arrangement. Choose
**Listen** to hear a sound, then click its tile. With the local bank, choose a patch and press **Add**. Without it the tile creates a built-in track. **Loops** offers 30 editable phrases
across Drums, Bass, Keys, Melody and Pads. Search by name, instrument, key or suggested
tempo. Click a card to add at the cursor or drag it onto a bar to create a new track.
The first loop sets the initial tempo. Subsequent previews and additions follow the
project tempo. Press **Loops** again or Esc to close the library.
**Open file** (Ctrl+O) browses Downloads and its subfolders. You can also drop a recording
or MIDI file from Files. Open a .vmedia project in an empty window.
A file from another folder leaves no copy in Downloads. A saved project has its recordings in it, so it does not need the
original files.

### Arrangement and recording

- The ruler counts bars and beats. The position display counts bars, beats and sixteenths.
  Choose 40–240 BPM and 2/4, 3/4 or 4/4. Instrument regions follow tempo and meter.
  Recordings stay in real time. The **Grid** starts at 1/16 and offers 1/8, Beat, Bar and Free. Hold Alt for fine positioning. The Split guide uses the exact pointer position.
- Import WAV, MP3, FLAC or Opus. The first track sets the rate and mix format. Later
  imports are converted to the project rate. Stereo recordings mix down in a mono project.
  Before adding the first instrument, choose 44.1, 48 or 96 kHz in Add. The default is stereo 48 kHz, 24-bit PCM.
- Scroll over the arrangement to reach hidden tracks. Click a name to select a track or
  its pencil to rename and recolour it. Compact headers keep names and segmented
  peak meters visible while editing. Use Mixer for volume, mute and solo. Collapse the
  active panel to make room for full headers.
- Drag a track up or down by its name to put it in another place. Its clips, mixer
  settings and colour go with it. Esc puts it back. **Move up** and **Move down** in its
  right-click menu do the same.
- Click the ruler to place the playhead or drag a range. During playback a click there
  plays on from that place. Left and Right move the playhead by one pixel, or one frame
  close up. Shift+Left and Shift+Right adjust the selection end. Home and End go to
  either end of the song. Esc clears the range.
- Zoom by pinching on the touchpad, with **−** and **+**, the same keys or Ctrl+scroll.
  Pinching and Ctrl+scroll keep the place under the pointer. With two fingers, up is
  closer. One pinch out stops at the whole song. Pinching needs m94 or later. With a range selected, + shows it first. The closest view shows single samples.
  Scroll sideways, Shift+scroll or drag the bar above the ruler to move along the song.
  F or **Fit** shows all of it. Close up, cuts and the playhead land where you point and
  hold to a grid line only when next to it.
- Shift-drag inside a clip to select a range on its track. Right-click inside the
  highlighted range and choose **Delete selection** to remove it and close the gap.
- Drag a clip from anywhere inside it to move it along its row. Its ends hold to the ends
  of other clips and to the grid, and Alt moves it freely. Ctrl-drag makes a copy. Drag
  either edge to trim it. The right edge of an instrument region also repeats it.
  Double-click an empty place in an instrument row for a new region. Thin seams show
  loop boundaries.
- Drag a recording to another audio row to play it with the settings of that row. Straight
  up or down it keeps its time. Where clips overlap both play, and the lower one shines
  through. **Move to a new row** in its right-click menu gives it a row right below.
  Instrument regions stay in their row, because they play its patterns. A frozen row takes
  no other clips.
- Delete or Backspace removes the chosen clip or range and closes the gap. Shift+Delete
  leaves the gap. Removing the last clip of an audio row removes the row, and Ctrl+Z
  brings it back. Deleting a row leaves its recording where clips on other rows or drum
  pads use it. A row that you emptied by dragging stays. Right-click a clip, a track or an empty row for its menu. A clip's
  menu sets its volume from −36 to +12 dB.
  Adjacent full repetitions with matching pattern, phase and gain can join into a
  single region after a move, paste or duplication. Drag the end dots of recorded
  audio inwards to fade it. **Split** (C) shows a guide under the pointer. Click to
  divide the region. Esc exits the tool. S or Ctrl+B splits at the playhead, during playback at the sound.
- Ctrl+C copies a region. Ctrl+X removes it after copying.
  Ctrl+V pastes at the playhead: a recording on the selected audio row, a region on its own. Ctrl+D duplicates. **Crossfade**
  overlaps the nearest adjacent pair by up to 20 ms. Ctrl+T trims to the selection.
  Ctrl+Z undoes and Ctrl+Shift+Z or Ctrl+Y redoes. The limits
  are eight tracks, 128 clips and 128 undo steps.
- Space starts or stops playback. **Loop** repeats the selection or the range from the
  cursor to the end. The metronome plays during preview and overdubs. Moving, trimming,
  splitting and removing clips, moving and deleting rows, undo and redo, loop previews, instrument additions, tempo
  changes and project saving are available during playback.
  Tempo changes restart playback at the corresponding position. Importing or starting
  a microphone take stops preview. Each pass begins with fresh effects buffers.
- Enable the system mic switch before choosing **Microphone** or the red transport button.
  **Count-in** plays one bar before capture. Recording adds a stereo 16-bit take at the
  cursor. Existing tracks play at source speed without master effects. Stop or Space
  finishes the take. Switching the mic off also ends capture. Keep the project open
  until saved. V-Media has no system mix capture access.

### Live guitar

Choose **+ Add → Guitar / USB amp** with playback stopped.
Connect a powered Mustang Micro Plus using a USB data cable. Choose a clean
preset with little or no reverb on the amp. Enable the Voidix microphone
switch, close other microphone recordings and use wired headphones.
Start with a low headphone level.

**Monitor** opens the Mustang input and sends processed stereo audio to the
system output. Input gain in m85 starts at +12 dB and reaches +30 dB.
Raise it a few dB at a time. If the meter says Limiting often, lower the
input gain. The stereo limiter controls peaks in the processed take.

For **Nylon** or **Steel**, select **Live** (**Strum** in m85) to shape
the incoming string sound with a resonant body model. This approximates the
tone while keeping your chord voicings, bends and timing. **Picked notes** uses the local
GeneralUser GS guitar samples, triggered by one clean note at a time.
At 100% Effect mix only the sample reaches the processed output. The meter
shows the detected note. Mute other strings between picks. Chords, rapid
repeated notes and distorted input can confuse detection. This mode
adds a short detection delay and rounds pitch to the nearest semitone.

Lo-fi Tape adds saturation and pitch variation,
Dusty reduces sample resolution and Drift mixes a detuned copy with the
original. Adjust Effect mix and Output while playing. Keep the meter out of
the red. If you hear the amp directly as well, use headphones on the
computer to isolate V-Media's output.

**Record take** starts a new audio clip at the cursor, with existing tracks
playing as backing. Recording includes the tone, mix and output changes
made during the take. **Finish take** or Space ends capture. Press Space
again to hear the result. Stopping a monitor-only session creates no clip.
The guitar panel uses USB audio. It creates no MIDI events.

If the input fails, check USB data support, amp power, the system mic
switch and other active recordings. V-Media requires a USB capture device
whose product or stream name contains Mustang and Micro. It never falls
back to a built-in microphone for this panel.

### Local sounds and loops

With the vmedia-local package or [local library](../tools/voidix/README.md#local-v-media-library),
select an instrument tile, choose a category and search by name. Click a name or
Listen to preview the selected pattern. Add creates a track and Use changes
the existing sound. Like adds the sound to Favourites. Recent lists the last choices.
Use Built-in to return to native synthesis. Tape and Dusty are processed GM sounds.
Simple mode offers strum direction, spacing and velocity variation for pitched sounds.
A short chord limits spacing so all notes can start before the next step.

Set **Key** on the toolbar and Major or Minor scale lock in the piano roll.
Right-click an instrument, beat or audio clip and choose **Save clip as loop**.
The private Loops library holds 128 saved loops. Reusing one follows project
tempo and shifts pitched notes to the selected key. Stop playback to add an audio loop. Audio follows tempo and key on insertion. Kits that
refer to imported recording tracks need a project instead. On a drum lane,
use Kit sample to borrow that lane from a different kit. A swing value of zero
inherits the track setting.

### Sound and Advanced

Existing projects open with the dock collapsed. Click a track name for sound controls.
Double-click a clip for its piano roll, beat grid or waveform. Drag the top divider
to resize the dock. **Hide** collapses it. Right-click a clip or track to rename,
recolour, duplicate, split, delete or bounce it. Bounce adds a muted recording of
the selection with track processing, before master effects. Unmute and solo it to listen.
**Make unique** copies an instrument pattern into an unused slot. **L** toggles looping,
**R** starts or stops recording and Space starts or stops playback. Typing keys take
priority over unmodified note shortcuts.

Open **Choose sound** or **Choose kit** and use **Listen**
to compare presets. Select a name to apply it. Adjust swing or brightness and
set Space for the room effect. Switch from **Simple** to **Advanced** for additional tabs. **Mixer** shows named channels side by side with peak meters, volume,
stereo pan, mute, solo, a 250 ms delay send and a short room send. Master volume has
its own strip. **Automation** interpolates between 16 repeating volume points.

Select an instrument region and choose a pattern A–H. Regions with the same letter
on one track share edits. The first four letters appear together, with a button to
switch groups. VMP3 arrangements open as editable runs of each pattern where
clip capacity and fades allow. Older shared patterns remain accessible through an audio track.

- Both editors have a 1–64 step count. Click the step count to change it. Switch
  pages to reach the next 16 steps. A longer pattern extends the selected region when
  there is room. Click a velocity bar to adjust the whole column.
- **Beats** has six lanes and three kits. Select a drum name to open its panel beside
  the steps. Use the arrows to browse built-in sounds and imported recordings. Each
  has a **Listen** button. Select a name to assign the sound to the pad. Adjust volume
  and pitch independently. A sample starts at the beginning of its source and stops
  at the step boundary. Mute the source track to hear it only on the pad.
- Scroll in **Piano roll** to reach five octaves. **Key size** adjusts the visible
  range. **Scale lock** highlights the major or minor scale for the project key and moves out-of-scale clicks
  down. **Chord** offers single notes and triads. Choose an option in the row below
  the grid. Drag the light right edge of a note to change its length in sixteenths.
  **Align** moves note starts to the preceding division of the selected **Grid**.
- Enable **Typing keys** to play A W S E D F T G Y H U J K. **Setup** can enable
  read-only MIDI input from the first available keyboard via vaudio. This remains
  off until requested and closes on disable or exit. Notes advance step by step
  while stopped or enter at the playing step within an instrument region.
- Standard MIDI files (format 0 or 1, up to 4 MiB) import the first eight bars
  of note attacks on the sixteenth grid. The first supported family determines
  whether pitched parts are merged or channel 10 drums are used. Import reads
  initial tempo and supported meter in an empty song. Held notes are limited to
  a bar on import. Controllers are omitted.

### Track processing

In Advanced, open **Track FX**, select one of four slots and choose an effect
above it. Change the amount, reorder slots with the arrows or bypass a slot.
Use Original for sampled sounds. The synth alternatives are Sine, Square and Saw.
Attack, release, filter, LFO, tuning and sample start affect the native voice.
Master controls the delay and room returns. **Curves** edits one of 18
parameters across the song at 128 points. Use More for the second group.
Enable **Record moves**, play and move a supported slider on the selected
channel. Disable recording before adjusting the mix again.

Right-click an unmuted track and choose **Freeze track** to render a copy
and mute the source. Reserve a free track and clip for this. Right-click the
copy and choose **Thaw track** to remove it and restore the source.
With the optional helper, **Print FX** creates a muted copy with CHOW Tape,
ToTape6 or ToVinyl4 at fixed settings.

**Setup** requests a playback buffer of 20–200 ms. Play once to see the ALSA
buffer size. Hardware latency remains unknown. The CPU readout measures the
playback worker. Output follows the vaudio system device.

### Master effects

Select **Effects** to adjust the full mix. A time selection limits preview. Click a parameter
value while stopped to type an exact integer. Use **On/Off** to bypass the selected group.
The arrows move a group in the signal chain. Timing always comes first. **Bypass** skips all
master effects in preview and export. **Reset** restores master defaults.

- **Timing** changes speed from 50% to 200%, pitch by ±12 semitones and fine tuning by ±99
  cents. In Independent mode, toggle **VoidEngine** for preview and export. Leave it
  off for Normal. Try **Formants** on vocals. During playback, VoidEngine applies a
  timing change when you release the slider. Stop playback before changing modes.
  Click **Independent** to link speed and pitch like tape. Input rates range from
  8 to 192 kHz. If high-rate playback stutters, try Normal for preview.
- **Comp** adjusts linked compression threshold, ratio, attack and release.
- **EQ** has two modes. **Regular** adjusts bass, mid and treble. Centre moves both
  crossover frequencies together. **Advanced** offers ±12 dB at 63, 125, 250, 500,
  1000, 2000, 4000 and 8000 Hz. Bands at or above half the sample rate are inactive.
  Switching modes preserves both sets of values. Only the selected mode affects the mix.
  Projects using Advanced settings require m78 or later. Older projects open in Regular.
- **Mix** adjusts master gain, stereo balance and fades at the edges of the arrangement.
- **Space** controls reverb mix, decay, delay time and echo level.

### Saving

**Save** (Ctrl+S or Ctrl+Shift+S) writes a .vmedia file to Downloads. It includes
the **complete recordings, including muted and trimmed material**, current clips, effects,
patterns and automation. Clip names and colours use VMP6. Library sounds and strum use VMP7. Long patterns, key and lane controls use VMP8. VMP9 stores track processing, curves and freeze links. Library patches require the same external bank. Older projects still open.
A project with clips away from their own row uses VMPA, which holds each recording once. Kits up to m93 cannot open
those. Other projects keep the older formats.
Autosave is enabled by default and can be disabled in **Setup**. A minute after
an edit, the app saves a private recovery copy with full source recordings. While the
recordings stay the same, later copies hold only the edits.
After interruption, launch without a file to recover a project and save a copy.
Closing a changed project asks whether to save it. Closing normally removes the recovery copy for that window.
The undo stack is session-only. Use a new name for each version.
Keep source files available until the save finishes. Reopen the project in an empty window.

**Export** offers WAV, stereo 16-bit FLAC, MIDI and Stems. Stems creates a .stems directory of numbered full-length WAV tracks before master processing. The installed desktop from m83 and local builds with LAME offer MP3 at a target of 192 kbps. MIDI exports pitched
note lengths and short drum hits. Overlapping events on one track
can prevent MIDI export. WAV and FLAC render the whole mix. The lower time display
shows processed duration. With reverb or echo active, **Tail**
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

## Apps

All apps are in the column's lists: All apps, Installed, Updates, Games, Create, Internet and Voidix. **Ctrl+F**
searches. A click on a card opens the app's page. The button installs, opens, updates or, during a download, cancels.
The bin beside it removes the app, as **Remove** on its page does. Parts of Voidix (Files, Settings, Terminal, Activity and Apps) have none.

Remove asks first and says how much space it frees. **Also delete** is off: it would delete what the app keeps in
`~/.apps/ID` (its settings, saves and sign-in), or for Unity and Blender the projects in their folder.

Updates are looked for only when you click **Check for updates**. Steam and Minecraft update themselves. An app that is open has to be closed first.

In Terminal, `vstore` does the same: `vstore list`, `vstore install steam`, `vstore remove steam`, `vstore check`.
The log of the last install is `/run/vstore/ID.log`. How the catalogue works and how to add an app is in
[store/README.md](../store/README.md).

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
