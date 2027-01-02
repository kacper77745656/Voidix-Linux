# Voidix releases

Settings → About displays the kit name. Package versions track individual components.

## m118 (2027-01-02)
- V-Music no longer crashes at **Add songs** above an album of your own that has songs already. Nothing was lost: albums are saved with every change [voidix-apps].

## m117 (2027-01-02)
- V-Music: albums of your own. **New album** on the Albums page, with your own order (drag the songs) and a cover. In such an album each song can have a sound of its own: speed, pitch, reverb, bass, stereo and equalizer. It is used only when the song plays from that album. The song's file and the rest of your library stay as they are [voidix-apps].
- V-Music: **Listening** in the sidebar shows how long and how often you listened, for each week, month, year and all time, with the songs you played most and a history of every song. A play counts after 30 seconds or half the song. It is kept only on this computer, and Settings can delete it [voidix-apps].
- V-Music: playlists and every other list have **Play** and **Shuffle**. Right-click a playlist for a menu, or use the play button on an album's cover. "Add songs" is sorted and can be searched [voidix-apps].
- V-Music sounds better. The reverb was a single echo that repeated itself and is now a real room, which also fades away after the last song. Jumping in a song, resuming, loops and every change of a setting no longer click. Crossfades no longer get quieter in the middle. **Even volume** also works for songs without loudness information: it measures them once [voidix-apps].
- V-Music no longer writes its whole library at the start of every song, shows its window before it looks through watched folders, and saves plays and your place in a song when the computer is shut down [voidix-apps].
- Pausing or skipping no longer clicks, in every app that plays sound: the mixer lets the last 10 milliseconds fade away [voidix-core].

## m116 (2027-01-01)
- Workshop is fast with big jobs. Writing, scrolling and moving the mouse could stop the window for about half a second each time, because every picture measured the whole chat again, also the parts one cannot see. Now it remembers them: with a chat of 1,400 entries a picture takes about a millisecond [voidix-apps].
- Workshop keeps what you are writing. A half-written message to a worker was thrown away when you opened another chat, and so were pictures for the manager. Each of them has its own text now, until it is sent [voidix-apps].
- Workshop could crash when you deleted the text in the box and pressed an arrow key, Home or End right after it. Fixed [voidix-apps].
- Workshop: messages from the team that have several lines are shown in several lines, and they and error messages can be marked and copied [voidix-apps].

## m115 (2026-12-30)
- V-Media: songs and exports (FLAC, MP3, MIDI and separate tracks) that you save in Downloads can be opened by your other apps. Until now only V-Media itself could read them, so V-Music could not play a song from V-Media, also not when it was dragged in [voidix-apps].
- Files: dragging a file from Downloads onto an app, or opening it with one, also works when another app had kept the file for itself. This helps with the songs that V-Media saved before [voidix-desktop].
- V-Music says so when it may not read a file, and no longer lists such a file from a watched folder [voidix-apps].

## m114 (2026-12-30)
- V-Music plays V-Media's own songs (`.vmedia`), without an export first. They sound exactly like V-Media's export, with all tracks and effects, and V-Music never changes the file. Songs in Downloads or another watched folder show up by themselves, and after you save a song again in V-Media, V-Music plays the new version. **Edit info** gives such a song a title, artist, album and cover, which V-Music keeps for itself [voidix-apps].
- Files: a V-Media song can be dragged onto V-Music [voidix-desktop].

## m113 (2026-12-28)
- Restarting or shutting down right after the start no longer brings back the version before. Voidix counted a start as good only after 10 seconds, so two quick restarts looked like two failed starts, and a new version was given up although it worked. A click on **Restart** or **Shut down** now shows that the start worked. The power button and Ctrl+Alt+Delete do not count in the first 10 seconds, because they are also what one presses when the screen stays black [voidix-core].
- PCs that were installed from the stick: restarting or shutting down soon after the first start of a new kernel no longer throws that kernel away. After a click on **Restart** or **Shut down** the next start tries it again. If the PC loses power at the moment a new kernel is accepted, the next start finishes that, and the one before stays in the boot menu as "Voidix (previous kernel)" [voidix-core].

## m112 (2026-12-28)
- V-Music: a song that you remove from the library stays away. Until now it came back at the next start when its file was in a watched folder, such as Downloads. The file itself is not deleted. **Add music** brings a removed song back, and so does opening its file [voidix-desktop].

## m111 (2026-12-28)
- Games from Steam get the whole screen when their window is as large as the screen. Until now Voidix's window buttons lay on the game's top left corner and the dock on its lower edge: in Terraria a click on the first inventory slots closed the game. Windows+Down makes the game a window, Windows+Up gives it the whole screen again [voidix-desktop].
- Terraria's inventory, menus and Settings button have a readable size on large screens. The game measured its interface once, in the small window of its very first start, and kept that for ever. Voidix tells it the screen's size before that, and corrects settings that already have the tiny size. Steam needs this one: Apps, Updates.
- A game that does not answer after you closed it has 20 seconds instead of 5, because it may be saving. If it has to be ended, only the game is ended and no longer Steam with it, so Steam can still bring your saves to the cloud [voidix-desktop].

## m110 (2026-12-28)
- Workshop: jobs can be deleted. Past jobs has a bin next to each one; it asks first, and takes the chat, its Claudes' conversations and their finished copies of the code. A copy with work that is nowhere else stays, and it says where.
- Workshop knows commands. Type `/` and a list shows them, with your own skills: arrows and Enter or a click choose, Tab completes. `/compact`, `/clear`, `/context` and `/usage` show what they did, and a mistyped command is not sent before you press Enter again.
- Workshop uses less of your Claude plan. Workers start with about half as much to read, work at an effort that fits the part, and long conversations are shortened earlier. A long conversation that was paused for about an hour or more does not carry on by itself any more: Workshop offers to shorten it first [voidix-apps].

## m109 (2026-12-28)
- New in Apps: Workshop. You talk to one Claude, the manager. For a big job it shows a short plan, and after Start it gives the parts to several Claudes that work side by side, each in its own copy of the code. You see what each one does and how far it is, and the manager checks and merges their work. It runs the Claude Code that you install yourself, with your own Claude account, and works outside the sandbox like Terminal [voidix-apps, voidix-desktop].
- Apps can let an app work while its window is hidden, when the app needs that. Settings, Apps can change it [voidix-desktop].
- An update brings the new version of every app of Voidix's own that is installed, without a list that has to be kept [voidix-core].

## m108 (2026-12-28)
- Programs that you install for yourself, such as Claude Code, start by their name in Terminal. It now also looks in `~/.local/bin`, after the system's own programs [voidix-desktop].

## m107 (2026-12-27)
- Faster from the password to the desktop, and after every unlock: services no longer wait for each other. The password check on the lock screen is a third faster [voidix-core, voidix-desktop].
- Wi-Fi joins a known network in a fraction of a second instead of three to four, prefers strong 5 GHz, and names of websites are looked up as soon as there is an address [voidix-core].
- Mistral 0.11: scripts run two to three times faster, scrolling costs a third, and photos, large tables and gradients are drawn in a half to a tenth of the time. After a script changed something, only what it can reach is worked out again. Hidden tabs give memory back.
- Spotify's sound needs a third of the work. Apps, Updates offers Spotify once more for that.
- Limits for apps fit the PC: by its threads, its battery and AMD's boost [voidix-core].
- Updates also look at the parts of the PC. After you put in another graphics card, processor, Wi-Fi card, sound card or SSD, Voidix says so once, and Settings, Updates offers "Fit Voidix": a kernel with the right drivers and firmware, the graphics programs for the card, and the programs tuned for the processor. The old kernel stays if the new one does not work with the part. See `docs/updates.md` [voidix-core, voidix-desktop].
- Steam gets the 32-bit graphics drivers for the PC's own card: AMD or NVIDIA, and not only Intel. Windows games that are 32-bit, and Steam's own 32-bit programs, need them. A PC downloads only those for its cards [voidix-apps].
- Windows games in Proton use the kernel's own version of Windows' locks (NTSYNC), and those that call Windows' kernel directly work (syscall user dispatch). Only games see `/dev/ntsync` [kernel, voidix-core].
- Installed PCs are protected against the Retbleed processor flaw, which AMD Ryzen up to the 3000 series and Intel's 6th to 10th generation have. The kernels built for PCs said "Vulnerable" until now [installer, kernel].
- The kernel fits the PC better: USB headsets, memory cards and screens on USB-C work also when nothing was plugged in during the installation. Older USB ports, Thunderbolt, several memory nodes, the processor's caches and a battery are taken into account [installer].
- An update works out the options of its kernel afresh from what the PC has, so that improvements reach PCs that were installed earlier. A PC builds only a kernel that is newer than its own, and keeps it only if its sound cards still work, too [voidix-core].
- Voidix's own programs are on the stick tuned for each kind of processor, so a new PC has the right ones from the start.
- The stick knows more hardware: touchpads (Elan, Sentelic, Synaptics), Broadcom Wi-Fi, common USB Wi-Fi sticks, and Thunderbolt in laptops from before 2019.
- Installer: the bar shows how far it really is. SSDs, hard disks and memory cards have their names. It says so when the PC's RAID mode hides an SSD. Large disks have more room for files.
- Memory is put together when a graphics driver needs a large piece. Until now files were thrown out of memory instead [kernel].
- The reference laptop gets its own programs in updates, not the general ones for its processor [voidix-core].
- Every app was gone through for its use of the processor and memory. An app draws only what changed on screen, and nothing while its window cannot be seen. Most apps start with a quarter of the work, and a click costs a tenth or less [voidix-desktop].
- V-Music needs a third less of the processor in "Now playing", less than half while the pointer moves over it, and rests between refills when it is covered. Pausing no longer loses a moment of the song.
- V-Media plays with half the work, and a long undo history takes a small part of the memory. Echo and room that only automation turns up are in exports, too; they were missing.
- Terminal: pasting a large text no longer hangs the window. Output is taken in up to five times faster, and the scroll-back takes a sixth of the memory.
- Large Spreadsheet, Database and Writer files open, scroll and save faster. A chart in Spreadsheet follows its cells when rows or columns are added or removed.
- Choosing an area for a screenshot costs a fortieth of the work, and pictures are written in under half of the time.

## m106 (2026-12-26)
- Updates install on PCs without Intel graphics. The desktop and the apps said that they need Intel's video driver, which the Installer rightly removes from a PC with an AMD or NVIDIA card, so m105 was refused there [voidix-desktop, voidix-apps].
- An update that cannot be installed says why, and not only where the log is [voidix-core].

## m105 (2026-12-26)
- Updates: Settings, System, Updates looks for a new Voidix, shows what is new, and downloads and installs it with one button. In Terminal: `vupdate`. Nothing looks for updates by itself. The version from before stays and comes back when a new one does not start [voidix-core, voidix-desktop]. See `docs/updates.md`.
- An update can bring a new kernel. Each computer builds it for its own hardware, starts it once on trial, and keeps it only when the desktop came up and no graphics or network card lost its driver. The kernel from before stays in the PC's boot menu.
- Voidix's own programs come tuned for each kind of processor: every generation of AMD Ryzen, and Intel Core since the fourth. The computer finds out what it has and takes the right ones by itself.
- `vx` knows which system version runs when it works on another system folder (`--root`) [vx].

## m104 (2026-12-26, installer stick)
- An installed PC gets the firmware of its graphics and Wi-Fi cards again. The Installer looked for it under a wrong name and kept none, so the first real PC started with a huge, very slow picture and no Wi-Fi [installer].
- The Installer stops before it erases anything when it cannot find the firmware of the graphics card, and does not accept a kernel without it. It warns when Voidix has no driver for the graphics card.
- Older AMD graphics cards work: Radeon HD 7000, R7 and R9 200 and 300.

## m103 (2026-12-26, installer stick)
- US keyboards: the Installer asks for UK or US on its first page. The choice counts at once, on the installed system and at its password screen [voidix-core, voidix-desktop, mistral].
- Installing keeps the PC cooler: the kernel is built with half of the processor and without turbo, and waits when the processor is too hot. The Installer shows the temperature.
- A crash log on the stick while Voidix installs: temperature, progress and the kernel's messages every three seconds. After a PC went off, the Installer says what happened. A finished installation deletes it.
- The list of disks says when an installation of Voidix on a disk did not finish.

## m102 (2026-12-25, installer stick)
- Voidix can be installed on other PCs from a USB stick. The stick starts a live system with the drivers and firmware of most PCs, shows what it found, erases the chosen disk, encrypts it and builds a kernel for that PC with only its own drivers [installer, voidix-core, voidix-desktop]. See `docs/install-stick.md`.
- Packages on the stick run on any 64-bit PC with AVX2, with graphics drivers for Intel, AMD and NVIDIA cards.
- The size of text and windows follows the display: 1 on ordinary monitors, 2 on dense ones [voidix-desktop].
- The time zone can be another than London: programs follow `/etc/localtime` [voidix-core].
- A PC without a backlight, battery or lid shows no controls that do nothing [voidix-desktop].

## m101 (2026-12-25, local update for m84 and later)
- Games may use the whole processor instead of half of it: Steam and what it starts, Minecraft and CurseForge. In Power Saver they get two cores, like every app [voidix-core, voidix-apps].

## m100 (2026-12-25, local update for m84 and later)
- Games in Steam start. Steam starts every game through a small 32-bit program, and Voidix had no 32-bit libraries, so each game ended at once. Steam brings them now, with 32-bit graphics drivers for older games. Only Steam sees them [voidix-core, voidix-apps].
- Games can take the mouse: turning around in a first-person game no longer stops at the edge of the screen. A game's own pointer replaces Voidix's arrow [voidix-desktop].
- Large games and Proton may open more files and use more pieces of memory [voidix-core].
- Apps offers an update when Voidix's part of an app that updates itself has changed. Steam needs this one: Apps, Updates [voidix-desktop].

## m99 (2026-12-25, local update for m84 and later)
- Opening a recording or project from another folder in V-Media no longer leaves a copy of it in Downloads, whether you save or not. Saved projects have their recordings in them as before [voidix-desktop, voidix-apps].

## m98 (2026-12-25, local update for m84 and later)
- Apps has a bin on the card of every installed app. It asks before it deletes the app, like Remove on the app's page [voidix-desktop].

## m97 (2026-12-25, local update for m84 and later; new boot file)
- 32-bit programs can run, which most older games need [EFI].
- Older Windows games in Steam use Voidix's own graphics drivers through Proton's newer 32-bit mode. Older Linux games that are 32-bit have no graphics drivers: choose a Proton version for them in Steam, under Properties, Compatibility [voidix-apps].
- The password screen at startup is the darker one of m55 and m56 again. The boot file of m73 had brought the old one back by mistake [EFI].

## m96 (2026-12-25, local update for m84 and later)
- New app: Apps. It installs, updates and deletes apps, without a restart. Column on the left, cards with one button, and a page for each app with its size, notes and Remove.
- New to install: Steam, the Minecraft launcher and CurseForge. Unity and Blender can be installed from Apps too.
- Voidix's own apps, Mistral, Chromium and Spotify are ordinary apps now: Remove deletes them and Install downloads them again. Files, Settings, Terminal, Activity and Apps are part of the system and stay. Voidix's own apps install without the internet.
- Your settings, documents and sign-ins stay when an app is removed, unless you switch on "Also delete".
- Older 32-bit games in Steam do not start yet. They need the boot file of m97.
- Starting an app a second time while the computer is busy joins the running copy. Before, it could end that copy, and unsaved work with it.
- Mistral 0.10 offers JavaScript with a small bar when a page looks empty or broken without it. It stays off until you allow the site.
- On sites you allow, Mistral has canvas drawings, workers, databases that last until Mistral closes, pop-ups, dialogs and XML. Layouts that adapt to the size of their box work everywhere.
- Video, WebAssembly, WebSockets, moving animations and the contents of frames do not work in Mistral yet.

## m95 (2026-12-24, local update for m84 and later)
- Music that is not 48 kHz, which includes CDs and most downloads, keeps its treble and fine detail in every app. A gentle limiter holds the loudest peaks that used to be cut off.
- Volume changes glide in V-Music and on USB and HDMI devices instead of stepping.
- V-Music's equalizer has a page with 16 bands from 20 Hz to 20 kHz, 20 parametric bands instead of 8, and steps of 0.1 dB. Changes no longer click. Saved settings still load.
- VoidEngine stays closer to the original when the pitch changes, most of all on drum hits, note starts and voices. It needs about a third of the CPU, so songs at 88.2 and 96 kHz no longer risk dropping out. Pitching up by 2 to 4 leaves slightly more slow flutter than before.
- Mistral 0.9 runs far more sites where you allow JavaScript: scripts can load data, use cookies of their own site and keep settings until Mistral closes, and modules, web components and text formatting for languages work.
- Requests by scripts to other sites carry no cookies, need HTTPS, never reach your own network and skip known trackers. Pictures and style sheets from known trackers and from your own network are blocked on every page.
- Menus and links in Mistral react to the pointer, also without JavaScript.
- Mistral fixes a memory error on allowed sites when the pointer was over text added by a style sheet. Other programs can no longer read the browser's memory.
- Canvas drawings, WebAssembly, workers and video do not work in Mistral yet, so YouTube does not either.

## m94 (2026-12-23, local update for m84 and later)
- V-Media: drag a clip from anywhere inside it, trim it at both ends and remove it, even the last one. Dragging with Ctrl makes a copy. Right-click a clip, a track or an empty row for a menu, which also sets the clip's volume.
- Pinching with two fingers on the touchpad works. V-Media zooms around the pointer, and Chromium zooms the page.
- V-Media also zooms with −, +, Ctrl+scroll or the keys, down to single samples, and keeps your place while you edit. Close up, a cut lands exactly where you point.
- V-Media moves recordings from row to row by dragging, and puts rows in the order you want when you drag them by their names. Overlapping clips both show and both play. Projects with clips on other rows cannot be opened by m93 or older. All other projects still can.
- Most V-Media edits work during playback, and undo and redo do too. Redo after deleting a track brings back the right recording.
- V-Media uses about 2% of the CPU while playing. Its waveforms appear at once at any zoom.
- V-Music: choose several songs with Shift or Ctrl and drag them onto a playlist or the queue. Click a column to sort. Albums play in track order. The arrow keys and Enter work in the list.
- V-Music remembers the song, its place, the volume, shuffle and repeat. It skips a song whose file is gone, and Settings can find and remove such songs.
- V-Music opens at once with many new songs and reads their tags while you use it. The search ignores accents.
- Mistral 0.8 draws far more of real pages: gradients, rounded corners, shadows, transforms, sticky headers, flexible and grid layouts, and PNG, JPEG, GIF, WebP and SVG pictures.
- Mistral runs the scripts of sites you allow on the real page, so buttons, menus and web apps on many sites respond. JavaScript stays off until you allow a site. An allowed site may also load scripts from other addresses, without cookies and with known trackers blocked.
- Mistral loads faster by keeping connections open, stays logged in on more sites, reads pages in older text encodings and lines up code with its own code font.
- Sites built from JavaScript modules (GitHub, MDN), and scripts that load data or store something, do not fully work in Mistral yet.

## m93 (2026-12-22, local update for m84 and later)
- Files keeps to the folder it was asked to work in. An app that swaps a folder in Downloads for a link while Files copies, shares or deletes no longer reaches anything outside it.
- Writer, Spreadsheet and Database ask before they replace a file that something else changed since it was opened. Files with very long names can be saved.
- A program that asks for a name and leaves without the answer no longer stops name lookups for everyone. One that sends without pause no longer blocks lookups or sound for the others.
- A long text in a field stays inside its box, and typing in one field no longer moves the text in another.
- Dragging files onto a place in the side column of Files keeps its name visible.

## m92 (2026-12-22, local update for m84 and later)
- Windows have a soft shadow and a thin light edge. The active window's is deeper. Maximised and snapped windows have none.
- Shut down, Restart and the power button ask first while a Writer, Spreadsheet, Database or V-Media document has unsaved changes. Save first goes through them one by one. A second press of the power button shuts down without saving.
- Now Playing takes its background from the album cover's colours.
- Files, Settings, V-Music, V-Media, Database, Activity, Screen Recorder and both viewers share one design: the same top strip, side column, search box, cards, menus and sliders. V-Music and V-Media have new icons.
- V-Music's library and Activity's names stay usable at half a screen.
- V-Music uses about a tenth of the CPU while playing, and its record spins twice as smoothly. Scrolling is lighter in every app. Album covers are sharp.
- V-Media marks unsaved projects in the window title and can save when it closes.

## m91 (2026-12-22, local audio update for m84 and later)
- VoidEngine plays the treble from the original recording instead of rebuilding it. Chords, low voices and drum hits stay clearer when the pitch changes.
- VoidEngine uses about 5% more CPU. Loud songs can still play slightly quieter than Normal.

## m90 (2026-12-21, local audio update for m84 and later)
- VoidEngine keeps the treble clearer when notes run into each other or glide, and no longer widens the stereo image. Low voices with vibrato can still sound soft at the very top.
- Loud songs lose less volume with VoidEngine on. They can still play slightly quieter than Normal.

## m89 (2026-12-21, local audio update for m84 and later)
- V-Music and V-Media replace High Quality with VoidEngine for independent pitch and speed. Existing V-Music presets retain their selection. Turn VoidEngine off for Normal.
- VoidEngine separates attacks from sustained notes, corrects the combined mix and supports optional vocal formant preservation. Both apps stream through the same engine and protect peaks after effects.
- V-Media applies VoidEngine slider changes on release. High sample rates can cause playback gaps, especially at 192 kHz.

## m88 (2026-12-21, local audio update for m84 and later)
- V-Music adds Simple EQ with Bass, Mid, Treble and Preamp, each adjustable by ±12 dB. Graphic and Parametric share the same signal path. Save mine stores all three views together.
- High Quality streams during playback and uses shorter pitch-analysis windows for vocals. Keep formants is available when changing pitch in Independent mode.
- V-Music adds queue and tools drawers. Save to file writes title, artist, album and optional front cover to the audio file.
- V-Media adds high-quality timing, floating-point mixing and Match project BPM for audio clips.
- V-Music spins the record at compositor frame cadence and moves the needle from the outer to the inner groove as the track progresses. Pause and seek update the displayed position.

## m87 (2026-12-20, local music preview)
- V-Music adds searchable library views, album art, playlists, watched folders, queue editing, play history, timed lyrics and a compact player.
- Playback adds graphic and parametric EQ, speed and pitch, Vinyl mode, effects, A–B repeat, sleep timer, ReplayGain and matching-format transitions. FFmpeg release 5 adds AAC and M4A reading and ALAC decoding.
- Shift-drag inside a V-Media clip to select a range. Right-click the selection to delete it and close the gap on that track.

## m86 (2026-12-20, guitar update for m84–m85)
- Live processes the incoming performance continuously with retuned Nylon and Steel body models. Picked notes uses a separate release tail and holds pitch through short interruptions.

## m85 (2026-12-20, local guitar update for m84)
- V-Media adds 0–30 dB of input gain, a +12 dB default and a stereo peak limiter. Start at low headphone volume.
- Nylon and Steel offer Strum for acoustic body modelling and Picked notes for single-note triggering with the local sample bank.

## m84 (2026-12-20, live guitar for m81–m83)
- V-Media adds live USB monitoring and processed audio takes for Fender Mustang Micro. Clean, Nylon, Steel, Lo-fi Tape, Dusty and Drift work with chords and bends.
- vaudio uses a dedicated capture request restricted to V-Media with the microphone switch on. Ordinary microphone recordings and Mustang capture cannot share a session.

## m83 (2026-12-20, V-Media audio packaging for m81 or m82)
- V-Media can export MP3 in the installed desktop with LAME 3.100. The first build downloads the pinned encoder source over HTTPS.
- The installed app discovers a separate local package with 432 sounds and kits, CHOW Tape, ToTape6 and ToVinyl4. The public archive contains no personal samples or plug-in binaries.

## m82 (2026-12-20, V-Media studio preview for m81)
- V-Media adds VMP9 sound controls, four inserts per track, drawable and recordable automation, freeze and thaw, saved audio loops, WAV stems, a playback CPU meter and buffer settings. Optional local builds support LAME MP3 export and offline CHOW Tape and Airwindows processing.
- V-Media adds an optional locally rendered sound library, strum, saved musical loops, a project key, 64-step patterns and per-lane drum sounds and swing. VMP7/8 projects with library sounds require the matching bank.
- V-Media adds a resizable editor dock, on-demand loops, clip and track menus, VMP6 clip names and colours, peak metering and private crash recovery. Ctrl+S now saves a project. Use Export to render audio.

## m81 (2026-12-20, local preview for m78–m80)
- V-Media shows multiple compact tracks above the editor, with segmented meters and hover handles. Matching repetitions join into regions. Drum controls dock beside the steps.
- Preview instruments and kits before choosing. Search 30 built-in loops by category, key or tempo and drag a phrase to a bar.
- The piano roll adds adjustable note lengths, 32-step patterns, piano keys, visible scale lock and named quantize choices. Held notes are stored in VMP5. Older projects remain readable [voidix-desktop].

## m80 (2026-12-20, local preview for m78 or m79)
- V-Media adds musical time, grid snap, metronome, count-in, draggable pattern regions with repeat handles, Split, clipboard editing and a loop browser. Sound opens first. Advanced gives the editor priority in small windows.
- Eight instrument presets, three drum kits, six adjustable drum lanes, velocity, scale lock, chords and side-by-side mixer channels. Add and preview loops, change tempo and save while playing.
- Import MP3, FLAC, Opus and MIDI. Export WAV, FLAC or MIDI. Optional recovery projects include full recordings. VMP1–3 files still open [voidix-desktop].
- V-Media can opt into read-only hardware MIDI input through vaudio. The sandbox keeps device paths hidden [voidix-core].

## m79 (2026-12-20, local preview for m78)
- V-Media's Add menu creates audio, voice recording, drum or piano roll tracks. The arrangement stays visible above the beat and note editors. Piano, bass, organ and synth voices have their own patterns, octave, mixer and regions.
- The Cut tool previews the split position under the pointer and splits the clicked region. The new instrument tracks can be moved, cut, mixed, saved and exported along with audio tracks. Existing VMP1 and VMP2 projects still open [voidix-desktop].

## m78 (2026-12-20, local preview for m77)
- V-Media fits four to eight colour-coded rows in the arrangement with mute, solo and level controls beside each waveform. Scroll to reach hidden tracks.
- Switch between Regular and eight-band Advanced EQ during playback. Projects remember both settings. m77 projects open in Regular mode [voidix-desktop].

## m77 (2026-12-19, local preview for m75)
- V-Media adds portable projects, up to eight audio tracks, microphone takes, clip editing and fades, live mixing, master effect ordering, a step sequencer, piano roll, reusable patterns and volume automation. Save song embeds full recordings. Export WAV renders the mix [voidix-desktop].
- The sandboxed V-Media app can use microphone input while the system microphone switch is on. System mix capture permissions are unchanged [voidix-core].

## m76 (2026-12-19, local preview for m75)
- V-Editor becomes V-Media. WAV files open on one stereo-aware timeline with a time ruler, looping and a track control panel. Adjust speed and pitch independently or link them. Mix, EQ, compression, fades, reverb and delay work during playback. Undo and redo include control changes. Export renders a new WAV and keeps unprocessed edits byte-exact [voidix-desktop].
- FFmpeg release 4 enables the local filters needed for tempo, pitch and sample rate changes [ffmpeg].

## m75 (2026-12-19, local preview)
- V-Music plays local WAV, FLAC, MP3 and Ogg Opus files. Create playlists, set or clear one to five stars, filter by rating and seek under the spinning record. Files opens MP3, FLAC and Opus in V-Music. WAV keeps V-Editor as its default [voidix-desktop].
- FFmpeg release 3 enables local audio demuxers, PCM decoding and libswresample for Opus and sample format conversion. Network support stays off [ffmpeg].

## m74 (2026-12-19, local preview for m73)
- V-Editor opens mono and stereo PCM WAV files from Files or Downloads. Select and preview audio, zoom, trim or delete, undo and redo, then export a new WAV with the original sample rate, channel count and bit depth [voidix-desktop].

## m73 (2026-12-19, local preview; new boot file)
- Spotify buffers 200 ms at the ALSA connection and uses Voidix's own band-limited converter when the music is not at 48 kHz. The mixer preserves 32-bit samples, retains unwritten parts of a period and uses 24-/32-bit device formats where supported [spotify, voidix-core].
- USB Audio Class headphones, DACs and audio interfaces are supported by the boot file. The mixer prefers a connected analog headset, USB audio, HDMI/DisplayPort, then onboard speakers. System volume and mute apply to USB and HDMI audio [EFI, voidix-core].
- Audio Recorder offers 16-, 24- and 32-bit PCM WAV at 48 kHz, with 24-bit selected by default. The mix is captured before device volume [voidix-desktop, voidix-core].
- Files shows USB drives and removable volumes in its sidebar. Click a drive to open it, or drag files and folders between drives and the usual folders to copy them. Eject a volume before unplugging [voidix-desktop].
- The boot file adds MBR and Apple partition tables and exFAT, ext2, XFS, Btrfs, HFS and HFS+ drivers. FAT32, NTFS and ext4 remain supported. Files opens HFS and HFS+ read-only [EFI].

## m72 (2026-12-19, local preview)
- Fixed a buffering stall when Spotify sends a block larger than the remaining space before playback. Signed-in playback still needs a hardware check [spotify].

## m71 (2026-12-19, local preview)
- Added a private Spotify playback adapter that sends audio to vaudio through ALSA. Signed-in playback still needs a hardware check [spotify].
- Moved Spotify’s window buttons away from the menu and navigation arrows [voidix-desktop, spotify].

## m70 (2026-12-19, local preview)
- Fixed incomplete redraws in scaled windows, including Spotify’s missing sign-in controls at 2× [voidix-desktop].
- Spotify uses Voidix window buttons and opens its sign-in page in Chromium inside Spotify’s sandbox [spotify].

## m69 (2026-12-19, Spotify preview for m68)
- Added Spotify to Home using the official Linux desktop client, with its own sandbox and network permission. Sign-in and playback still need hardware checks [spotify].

## m68 (2026-12-19, local preview)
- Chromium now detects a separately installed Widevine module each time it starts, enabling protected audio playback [chromium].

## m67 (2026-12-19, local preview)
- Screen Recorder keeps capturing when minimized on the unlocked desktop. Idle windows still suspend [voidix-desktop].
- Audio Recorder shows when sound arrives and warns if a saved WAV is silent or incomplete [voidix-desktop].

## m66 (2026-12-19, local preview)
- Snipping is now Screen Recorder. Choose Screenshot, Record screen or Audio Recorder at the top [voidix-desktop].
- Record screen captures the whole screen at its full resolution and refresh rate, for example 2880 × 1800 at 120 Hz, as MP4. The sound playing is included without loss. Find recordings in Gallery › Videos › Recordings [voidix-desktop, voidix-core].
- Audio Recorder keeps any sound playing as an uncompressed WAV, exactly as it goes to the speakers, even when muted. Find recordings in Gallery › Audio › Recordings [voidix-desktop, voidix-core].

## m65 (2026-12-19, local preview)
- Use the JS switch in the address bar to allow inline scripts for one site. Scripts start off. Turning them off stops them across that site's tabs [mistral].
- With JavaScript enabled for Google, Search can retry the same query once. Its cookies stay in memory even if you keep other cookies [mistral].
- Google verification pages can show manual forms. Interactive reCAPTCHA remains unsupported and may prevent results [mistral].

## m64 (2026-12-18)
- Mistral uses Voidix window dots on the left, roomier tabs and navigation, and a centred wind icon above search [mistral].
- Pages, text, controls and clicks follow the display scale [mistral].
- Choose Session only or Keep cookies when you first open Mistral. Change this later under Settings > Privacy [mistral].

## m63 (2026-12-18)
- Open the Mistral browser preview from Home using its wind icon. Try tabs, the address bar, Google search and Settings. Sites requiring JavaScript may not work yet [mistral, voidix-desktop].
- The four-square Home button returns to the desktop and the Settings preview. Files keeps its house icon [voidix-desktop].

## m62 (2026-12-18)
- Writer, Spreadsheet and Database give back 64 pixels of workspace. Click the active tab to fold the ribbon down to one row. Click any tab to reopen it [voidix-desktop].
- Find settings in a grouped sidebar with pinned search. Display and sound shows percentages beside its sliders [voidix-desktop].
- Preview Pills, Centred bar and Left bar over your wallpaper. Changes apply immediately [voidix-desktop].
- Colours puts the accent first. Windows groups appearance, behaviour and motion. Wallpaper shows larger previews [voidix-desktop].
- Home, Quick Settings, notifications, Files and Activity use softer corners and quieter outlines [voidix-desktop].
- Terminal and Database mark the active tab with a rounded selection. Image and PDF viewers have simpler zoom controls [voidix-desktop].
- Snipping has clearer capture choices. Paste a screenshot straight into Writer with Ctrl+V or Paste [voidix-desktop].
- Drag a file from Files into a compatible app. An occupied document stays open and the dropped file opens separately [voidix-desktop].
- Esc cancels a capture or leaves an idle viewer open. Ctrl+W closes the window [voidix-desktop].

## m61 (2026-12-18)
- Update directly from m57 with all changes from m58 through m60 and the same boot file as m60 [EFI, voidix-desktop].
- Writer shows A4 pages, one-inch margins and a page count. Text flows onto new pages and Ctrl+Enter adds a page break [voidix-desktop].
- Writer's Insert tab adds editable tables. Tab through cells, add rows or remove the current row [voidix-desktop].
- Insert a PNG or baseline JPEG through Files. Writer embeds pictures in the document [voidix-desktop].
- Writer saves pages, tables and pictures in VXD2 and exports them to Word. Older .vxd documents still open [voidix-desktop].
- Settings keeps search in the sidebar. Ctrl+F, arrows and Enter take you straight to a highlighted control [voidix-desktop].
- Personalisation has shorter labels and more compact window controls [voidix-desktop].

## m60 (2026-12-18)
- Update directly from m57 with the m58 display and Home scrolling fixes and the m59 charcoal colours [EFI, voidix-desktop].
- Writer, Spreadsheet and Database share full-height ribbons, a filename, fixed Save, Undo and Redo controls, File actions and Ctrl+W [voidix-desktop].
- Writer shows heading styles side by side. Use Ctrl+Alt+1 through 3 to apply them and Review to jump between headings [voidix-desktop].
- Spreadsheet groups charts, formulas and data tools by task. Ctrl+F searches visible cells, formulas and results. Enter and Shift+Enter move between matches [voidix-desktop].
- Database separates records from fields and gives the design grid more room. Save now writes valid design changes to the file in one step [voidix-desktop].
- Settings splits Personalisation and Power and security into tabs that stay visible while scrolling [voidix-desktop].
- Files highlights available actions and shows selection counts where space allows [voidix-desktop].
- Activity refreshes on F5 or Ctrl+R and reverses the order when you click a column again [voidix-desktop].
- Terminal marks the active tab. Ctrl+Shift+T opens a tab, Ctrl+Tab cycles tabs and Ctrl+Shift+W closes the session [voidix-desktop].
- Snipping shows the capture destination and closes from its menu with Escape or Ctrl+W [voidix-desktop].
- Image Viewer and PDF Viewer show filenames when space allows. F fits the view and Shift+Space goes back a PDF page [voidix-desktop].
- Settings > About shows m60 [voidix-release].

## m59 (2026-12-18)
- Update directly from m57 with m58's screen flicker fix and smoother Home scrolling [EFI, voidix-desktop].
- Apps, menus and the bar use cooler charcoal shades. Text fields now have a darker background than tiles [voidix-desktop].
- Settings > About shows m59 [voidix-release].

## m58 (2026-12-18)
- Disable panel self-refresh on the Galaxy Book5 Pro to stop the screen dimming on redraw and the typing area flickering in Terminal [EFI].
- Home now follows small touchpad movements and springs back at both ends, with search and power controls fixed in place [voidix-desktop].
- Settings > About shows m58 [voidix-release].

## m57 (2026-12-18)
- One update from m55 includes the m56 password underline and dots at startup and on wake [voidix-core, EFI].
- All ten desktop apps use charcoal surfaces, fine dividers and three text tones. Floating windows open in golden-ratio proportions [voidix-desktop].
- The bar and shell panels use a blurred backdrop at 92% opacity by default. Lower bar opacity choices carry over [voidix-desktop].
- Search and power controls stay in place as the app list narrows [voidix-desktop].
- Files, Settings and Activity gently spring back at the ends of touchpad lists. Turning animations off disables this [voidix-desktop].
- Image Viewer and PDF Viewer show hover and press feedback on toolbar buttons [voidix-desktop].
- Snipping uses about 20 MiB less memory for a 2880×1800 area capture [voidix-desktop].

## m56 (2026-12-18)
- At startup and on wake, a thin line replaces the lock icon. Dots appear above it as you type [voidix-core, EFI].

## m55 (2026-12-17)
- The bar, menus, window buttons and native apps now use near-black charcoal and muted blue [voidix-desktop].
- Smoke returns as the default and replaces the old Fold selection. Slant, Night, Mountains, Ridge and a simpler Fold are also available [voidix-desktop].
- Boot and lock screens show a small lock and masked dots on near-black. The rescue console uses the darker colours too [voidix-core, EFI].

## m54 (2026-12-17)
- Graphite surfaces, soft blue selections and clearer labels throughout the shell and all ten native apps [voidix-desktop].
- Window controls now line up across apps. Files has a flat icon toolbar, and Settings centres wide pages [voidix-desktop].
- The full-width bar is the default. The quick panel now has two evenly filled rows [voidix-desktop].
- Mountains, Fold and Coast replace the generated-in-code scenes. Personal pictures still work [voidix-desktop].
- Lock, disk unlock and the rescue terminal use the same palette [voidix-core, EFI].

## m53 (2026-12-16)
- Chromium's window buttons are on the left, close, maximise, minimise, in the same order as Voidix's own windows (chromium 158.0.8127.36-10).

## m52 (2026-12-15)
- The pills or bar, the start menu, the quick panel, right-click menus, notification cards and window previews have a dark edge instead of a light one (voidix-desktop 0.83).

## m51 (2026-12-15)
- Settings can be dragged by the whole top of its window, also its page title, not only the strip above the sidebar (voidix-desktop 0.82).

## m50 (2026-12-15)
- The window buttons are close, maximise, minimise from left to right; the three colours stay where they were (voidix-desktop 0.81).

## m49 (2026-12-15)
- Dragging a maximised or snapped window by its top row puts it back to its own size under the pointer (voidix-desktop 0.80).
- Dropping a window with the pointer at the top of the screen maximises it, also one that was maximised before the drag (voidix-desktop 0.80).

## m48 (2026-12-15)
- The window dots in Files and Activity sit as near the corner as Terminal's (voidix-desktop 0.79).
- A window can be dragged from anywhere in its top area, also starting on a button or tab; a plain click still clicks, and text fields are left out (voidix-desktop 0.79).
- Settings > Personalisation > Button symbols: Off, On hover or Always shows x, - and + on the window dots (voidix-desktop 0.79).
- Settings > Personalisation > Open apps: new app windows open maximised (the default) or at their own size; put back, they take their own size, centred (voidix-desktop 0.79).

## m47 (2026-12-15)
- Same as m46 (below). m46 was never installed: its source carried old generated shell-protocol files, so the
  compositor did not build (voidix-desktop 0.78-2).

## m46 (2026-12-15, not installed)
- The look redesign (voidix-desktop 0.78):
  - Windows have no title strip and no border. Our apps put three plain dots (close, minimise, maximise) on the left of
    their own top row; drag that row to move the window. Other apps get floating dots; move them with Windows key + drag.
  - The dots are Blues (deep cobalt, sky blue, ice blue) or Bright (magenta, amber, turquoise), chosen in Settings.
  - Terminal uses the same colours as the other apps.
  - The battery icon is symmetric while charging, its bolt is smaller and simpler, and it goes as soon as the charger is out.
  - Minimise, maximise and close animations: Flow (the window pours into its app icon), Scale, Fade or Off; Slow, Normal or Fast.
  - With the pill or bar at Background 0% and "Hide behind maximised windows" on, maximised windows reach the bottom of
    the screen; the pill or bar shows on hover or with the Windows key.
  - Settings > Personalisation: colours for the pill or bar, its text and icons, the accent and menus and panels (10 ready
    colours or Custom), window corners, maximise Full or Small gap, minimise into its app icon or one spot.

## m45 (2026-12-15)
- No more "no internet and wrong time" after the hardware clock resets (for example after a flat battery): Voidix never
  starts with a time earlier than the last one it checked online, so secure DNS and the time check work again by
  themselves (voidix-core 0.42).
- The time check uses both of its time servers again; one of them had failed every time since it was added (voidix-core 0.42).

## m44 (2026-12-11)
- Same as m43 (below), plus libjpeg-turbo 3.2.1 (libjpeg.so.62, needed by Poppler and the Image Viewer). m43 was never
  installed: its install stopped because that library was missing (poppler 26.12.0-2, voidix-desktop 0.77-2, libjpeg-turbo).

## m43 (2026-12-11, not installed)
- Image Viewer and PDF Viewer: Files opens PNG, JPEG and WebP pictures and PDFs in light native viewers instead
  of Chromium (true 1:1 zoom, camera orientation; PDF pages, zoom and pan). New libraries: Poppler 26.12.0 (with
  poppler-data), OpenJPEG 2.5.4, Little CMS 2.20 (voidix-desktop 0.77, poppler, openjpeg, lcms2).
- The Smoke and Night wallpapers use about 10 MiB less graphics memory, with every pixel the same (voidix-desktop 0.77).
- Writer: Find and Replace (Ctrl+F, Ctrl+H; Replace All undoes in one step) (voidix-desktop 0.77).
- Spreadsheet: cell address box, Fill Down (Ctrl+D) / Fill Right (Ctrl+R), AutoSum (Alt+=), the fx Insert Function picker
  (Shift+F3) and a Formulas tab, and 160 Excel functions such as XLOOKUP, SUMIFS, TEXTJOIN and PMT (voidix-desktop 0.77).
- Settings > Display and sound: pick when the screen dims, or Never (30 s to 15 min; 2 min until changed)
  (voidix-core 0.41, voidix-desktop 0.77).

## m42 (2026-12-11)
- Efficiency follow-up: Activity checks the system every 6 s while in the background (every 2 s when you use
  it), and Terminal redraws only the rows that changed, about 27% less processor time for fast output (voidix-desktop 0.76).
- Added USB and MTP support [libusb, libmtp].

## m41 (2026-12-10)
- The keyboard light no longer turns itself off after 15 s without input; it stays at its level until you change it with
  the light key or the quick panel slider (voidix-core 0.40).
- Efficiency work: the desktop redraws only the changed part of GPU-drawn windows such as Chromium; Files,
  Spreadsheet, Snipping and other apps use less memory or skip needless work, encrypted DNS no longer keeps a processor
  core busy when a connection stalls, the rescue terminal frees its screen memory when it hides, and `vx list` is about
  10 times faster (voidix-desktop 0.75, voidix-core 0.40, vx 0.6).

## m40 (2026-12-10)
- The quick panel (bottom right) has a keyboard light slider under the screen brightness: off, 1, 2 or 3. The level you
  pick comes back at every start; while the light is off for idle the slider shows the level it comes back at
  (voidix-desktop 0.74, voidix-core 0.39).
- Files: drag from a blank part of a row or from empty space to select several files with a box, like Windows Explorer;
  Ctrl flips the files under the box, Shift adds to the selection, Esc cancels, and the list scrolls at the edges
  (voidix-desktop 0.74).

## m39 (2026-12-07)
- Added a launcher entry for a local application.

## m38 (2026-12-07)
- Python can use HTTPS now: `pip` downloads packages, and Python programs can make secure connections (new package
  openssl 3.5.10, the long-term-support line; python 3.15.0 release 3 is built with it). Voidix's own programs still use
  Mbed TLS. (Kit m37 had the same aim but its openssl recipe did not build on the laptop; it was never installed.)

## m36 (2026-12-07)
- The keyboard light turns off after 15 s without a key, the mouse or the touchpad, and comes back at its level at the next
  key press; a level changed with the light key in the meantime stays (about 1 W of the 4.9 W idle draw) (voidix-core 0.38).
- The screen dims to 30% of your brightness after 2 minutes without input, and comes back at the next key, mouse or
  touchpad input; not while a sound plays (a video) (voidix-core 0.38, voidix-desktop 0.73).
- Voidix's own apps have slightly darker backgrounds (about 20% darker: windows, sidebars, text fields and Terminal)
  (voidix-desktop 0.73).

## m35 (2026-12-06)
- A new boot file for longer battery life: the screen's self-refresh is back on in its older mode (PSR1; the newer mode
  made the screen flicker), so the graphics part stops reading the whole picture from memory 120 times a second while
  nothing changes; the USB-C ports may sleep, and with them the Thunderbolt controller; and the kernel can report the
  processor's exact watts (boot file).
- A window of an app that is not one of Voidix's own (Chromium, LibreWolf, ...) that other windows hide completely is
  told it is hidden after 0.4 s and gets no frame signals: Chromium stops drawing (videos and animations too) until a
  part of the window shows again (voidix-desktop 0.71).
- USB devices that have no driver (the fingerprint reader, the Bluetooth chip) sleep instead of keeping the USB controller
  awake (voidix-core 0.37).
- Chromium's Memory Saver unloads tabs you have not looked at for a while sooner (Maximum), and the copy of its settings
  that Voidix keeps is made only when Chromium changed them (it started three small programs every 30 s) (chromium).

## m34 (2026-12-06)
- Apps and the bar send the compositor only the 64 x 64 pixel squares that changed, not whole rows: a blinking cursor sends
  about 5,000 pixels instead of 170,000 (voidix-desktop 0.70).
- Window titles are laid out once, not on every frame, and nothing of a window is drawn outside the part of the screen
  being redrawn (voidix-desktop 0.70).
- A frame redraws up to 4 separate parts of the screen instead of one box around all changes: the clock and a cursor far
  apart redraw about 14,000 pixels instead of 3.5 million (voidix-desktop 0.70).

## m33 (2026-12-06)
- A hover or a blinking cursor in Writer, Spreadsheet, Database, Files and Settings redraws only the rows that change, not
  the whole window: much less work for the processor (voidix-desktop 0.69).
- Text is drawn by Voidix's own font code, and PNG pictures, Snipping's screenshots and .docx / .xlsx files by Voidix's own
  compression code, instead of FreeType, HarfBuzz and zlib. Text looks the same; each app uses about 3 to 4 MB less memory
  (voidix-desktop 0.69).
- Terminal's scroll-back keeps each line without its blank end: a full one (5000 lines) takes about 4 MB instead of 14 MB.
  The console terminal too (2000 lines). After a reset (`reset`, ESC c) a scrolled-back view goes back to the live screen
  (voidix-desktop 0.69, voidix-core 0.36).
- Less memory in the compositor: a picture wallpaper is set without an extra 20 MB copy, and windows of other apps with see-
  through parts no longer get a map of every pixel (voidix-desktop 0.69).
- Files copies with the kernel's own copying (no buffer kept afterwards) (voidix-desktop 0.69).

## m32 (2026-12-06)
- m28's changes are back (generations 70 and 71, which had them, were rolled back): drag the seam between two snapped
  windows; Settings > Apps internet On / Local / Off; Activity's Network column; apps on their own network cannot reach the
  laptop's own addresses (voidix-desktop 0.68, voidix-core 0.35).
- A minimised window of Voidix's own apps (Terminal, Files, Writer, ...) uses far less memory: the app and the compositor let
  its picture go and keep a small copy for the pill's previews (about 40 MB less for a full-screen window). Bringing it back
  waits a moment for the app to draw it again (voidix-desktop 0.68).
- The compositor uses about 3 MB less memory and wakes up less: an app kept running in the background while hidden no
  longer wakes it every second; the fade of a window uses a picture only as big as the window (voidix-desktop 0.68).
- The shell shortens long titles with "…" the same way the apps do (voidix-desktop 0.68).
- The logs of the last 10 startups are kept in /var/log/voidix (current.log, previous.log, previous-2.log ...
  previous-9.log), so a startup that went wrong can be looked at later (voidix-core 0.35).

## m31 (2026-12-06)
- Chromium keeps your extensions (with their data) and your settings across restarts and reboots, as well as cookies and
  saved passwords; history, tabs and typed addresses still never reach the disk. [chromium 158.0.8127.36-8]
- Chromium no longer opens a "Profile error occurred" tab at every start. [chromium 158.0.8127.36-8]
- Chromium searches with DuckDuckGo again and its other Voidix settings (no history, no Google services) apply again: as a
  trusted app it runs outside the sandbox and did not see them. [kit: /etc/chromium link]
- Includes m29's Chromium memory changes (m29 was not installed).

## m30 (2026-12-01; new boot file)
- NTFS drives (Windows disks and sticks) can be read and written: `mount -t ntfs3 /dev/sdX1 /mnt` (kernel ntfs3, built in; files
  Windows compressed can be read too). Nothing mounts drives by itself yet. [boot file m30, voidix-release]

## m29 (2026-11-27)
- Chromium uses less memory: at most 4 renderer processes (more tabs share one), site isolation off, smaller caches (16 MB web cache, 8 MB GPU cache). Memory Saver was on already. [chromium 158.0.8127.36-7]

## m28 (2026-11-27; new boot file)
- Two windows snapped left and right: drag the seam between them to make one bigger and the other smaller; double click on
  the seam puts it back in the middle (voidix-desktop 0.67).
- Settings > Apps: a sandboxed app's internet is On, Local (your home network only: private addresses, no internet, no name
  lookups) or Off (voidix-desktop 0.67, voidix-core 0.34).
- Activity: a Network (down / up) column per app (voidix-desktop 0.67).
- Apps on their own network can no longer reach programs listening on the laptop's own addresses (a kernel filter: the new
  boot file has BPF), and they get IPv6 where the Wi-Fi has it (voidix-core 0.34, boot file m28).
- `/usr/lib/os-release` and `/etc/os-release` say which Voidix this is (new package voidix-release, in every kit from now on).

## Before 1.0 (kits m15 to m27, 2026-11-22 to 2026-11-25; the list is from the git log, not complete)
- m27, m26: Chromium keeps its profile, tabs, sessions and history only in memory; nothing is written to disk.
- m25: apps that have their own network start again, Chromium too (voidix-core 0.33).
- m24: boot file with the TUN device, needed for the per-app network.
- m22, m21: Files drag and drop; three-dot menu; Writer light and dark (voidix-desktop 0.63, 0.64).
- m19 to m16: Database revised like Microsoft Access, dark columns; Spreadsheet dark; Settings > About shows the kit
  (voidix-desktop 0.59 to 0.62).
- m15: brightness in 1% steps, faster scrolling and power off, less work for the GPU, wallpapers Slant, Smoke and Night,
  Writer's Open picks a document in Files (voidix-core 0.29, 0.30, voidix-desktop 0.47 to 0.58).
