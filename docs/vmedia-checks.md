# V-Media listening and visual checks

On m83 or later with vmedia-local installed, launch V-Media from the desktop.
For a plain build, run `~/vwork/plain/desktop/vapps/vmedia`.
Use a disposable song, stereo headphones at low volume and the
[optional library and helpers](../tools/voidix/README.md#local-v-media-library).
The public kit includes MP3 encoding. Sounds and Print FX require the local package. Keep the bank available when
reopening songs. The [workflow](apps.md#v-media) describes project limits.

## 1. Layout and clips

**Look.** Open Loops, add a Keys phrase and a Drums phrase, then press Esc
if the panel is open. Click a header, then double-click each clip. Expect
sound controls, notes and drum steps in the same dock. Drag its top edge,
shrink the window and check that two rows still fit. Rename a clip Verse A
from its right-click menu. Save with Ctrl+S and reopen. Check the name and
dock height when you open the editor again.

Drop a song in. Drag it by its middle, then trim both ends. Press + until
single waves show, cut twice and press Delete on the piece between. Press F.
Right-click the clip and lower its volume. Delete everything, then press
Ctrl+Z until it is back. Repeat a move and a cut during playback and listen
for the change on the spot.

Pinch two fingers apart over a word in the song. It should stay under the pointer
while the view gets closer, two or three times for one word. Pinch back until the
whole song shows. Do the same with Ctrl and two fingers up and down.

Drop a second song in. Drag it up onto the row of the first, half over it. Both
waveforms should show and both songs play. Lower the volume of that row and
listen for both getting quieter. Drag a row by its name above the other. Give the
second song a row of its own from its right-click menu. Save, reopen and compare.

**Listen.** Press L to enable looping and Space to play. Watch the header and
master peaks. Toggle a kick step in the drum editor. Listen for the change on
the next pass. Undo with Ctrl+Z, redo with Ctrl+Shift+Z. Change BPM during
playback and check both parts stay together. Stop with Space.

## 2. Sounds, strum and loops

**Look.** Select a pitched phrase. Open Choose sound, select Guitars and search
for nylon. Use Like and check Favourites. Clear the search, apply Nylon Guitar
and double-click the clip. Use Chord to stamp a triad and extend the notes.
Right-click the clip and save it as a loop. Find it in Loops by name.

**Listen.** Compare Nylon Guitar and Steel Guitar with Listen on the same
phrase. Click the track header and compare strum Off, Down and Up with wide
spacing. Listen for simultaneous attacks and then opposite picking orders.
Try Tape Tine Electric Piano and Dusty Tine Electric Piano under Lofi.
For audio, save a one-second WAV clip as a loop at 120 BPM in C, then add
it while stopped in a 90 BPM project in D. Expect about 1.33 seconds and
a pitch rise of two semitones. For Print FX, unmute and solo the new copy
to hear the processed take alone.

## 3. Advanced editing and mixing

**Look.** Choose Advanced, open Track FX, select slot 1 and click Bitcrush.
Add Chorus in slot 2, then swap them with an arrow. Open Curves → Pan and
drag from the bottom left to the top right. More exposes the remaining
parameters. Save and reopen to check the line and slot order. In Beats,
extend to 64 steps, page to the fourth group and add a hit on the last step.

**Listen.** Solo the pitched part in Mixer. Play from the beginning and
listen for the left-to-right move. Toggle Bitcrush bypass to compare the
rougher attack with the original. Raise the delay send and lower the delay
return on Master to check the repeats fade out. Clear the pan lane, enable
Record moves, play and move the selected channel's pan. Stop, disable Record
moves and replay the recorded sweep. Unsolo to check the last drum hit.

## 4. Input, playback and delivery

**Look.** In a new window choose Add → 48000 Hz → Piano, choose a patch and
press Add. Enable Typing keys in Setup. Press A, D and G in the instrument
editor and check for three notes. Disable typing keys before using shortcuts.
With a keyboard connected, choose Setup → Enable MIDI input and play three
more notes. This needs vaudio access for the assigned app identity.
Request 40 ms, play and check playback CPU and the reported ALSA buffer in
Setup. That readout excludes unknown hardware latency.

**Listen.** Compare typing and MIDI pitch, then try 20 ms and 80 ms between
plays. Listen for clicks or delayed attacks. Stop, right-click the track and
freeze it. Check for a muted source and an audible audio copy with the same
timing and level. Right-click the copy and thaw. Export WAV, FLAC, MP3,
Stems and MIDI with playback stopped. Reopen each in an empty window.
Compare the stereo mix across audio formats, check individual numbered WAVs
in the .stems directory and compare MIDI note timing. MIDI carries no recorded
audio or effect chain. MP3 can include encoder padding.

## Guitar preview

Start at low volume with a clean amp and wired headphones on the computer.
Choose Nylon → Live, 100% Effect mix and Monitor. The meter should show
output level. Alternate down and up strokes, change chords mid-ring, pick
a melody and mute the strings. Listen for gaps, extra attacks and lingering
notes. Repeat with Steel. Compare with Clean to isolate transport dropouts.

## Live guitar in m85

Start with low headphone volume. Select Nylon and Picked notes, set Effect
mix to 100% and start Monitor. Pick open strings one at a time. Expect E2,
A2, D3, G3, B3 and E4. Compare Steel on the same notes. Try +6 and +12 dB
on the same quiet phrase. Lower the gain if Limiting stays visible.
Switch back to Strum before testing chords.

From [Live guitar](apps.md#live-guitar), start Monitor. The meter should
follow each pick. With the amp on a clean preset, play the same chord through
Nylon, Steel and the three lo-fi tones. At zero Effect mix, the change between
tones should disappear. Check for gaps, doubled monitoring and lag.
Record four bars, switch tone halfway and finish the take. Look for one
waveform. Replay and check that the tone changes at the same point.
With the mic switch off, Monitor must fail without creating a clip.
