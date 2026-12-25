# How Voidix apps work together

A person who knows one Voidix computer should be able to use another without hunting for familiar actions. Use these guidelines when designing an app or reviewing a change. The checks below describe the intended experience. The last section tracks gaps in the current desktop.

## Keep the user oriented

Keep Home and Quick Settings easy to find in each supported layout. Try the same task with a left-aligned bar, a centred bar and pills. The colours, wallpaper and animation settings can change. The route to the task and the meaning of each control stay familiar.

Keep the window controls together at the upper left in the order Close, Maximise or Restore, Minimise. Leave space to drag the window. Give the work itself as much space as the task allows.

| Where | What someone should recognise immediately |
| --- | --- |
| Writer, Spreadsheet, Database | Save, Undo, Redo and tabs share the top row. Click the active tab to fold the ribbon, then any tab to reopen it. In narrow windows, File shows the document name. |
| Settings | Keep search pinned above Device, Personalisation and System. Highlight the current destination. A search result reveals both the destination and the control. |
| Files | The current location, the selected items and the destination of a file operation. |
| Image Viewer, PDF Viewer | The name of the file at the left. At the right the page, the zoom, Fit and 100%. |
| Terminal, Screen Recorder, Activity | The active session, the page and capture mode or a running recording, or the selected process. Keep the header compact. |

Check the smallest supported window and the normal laptop scale. A primary action that disappears at the minimum width is a navigation problem.

## Build on the shared frame

Every app starts from the same parts in [`vui.h`](../desktop/vapps/vui.h). Use them before drawing something of your own.

| Part | Place and size (logical pixels) | Shared control |
| --- | --- | --- |
| Top strip | 48 high, window buttons first, then the app's name, the page's buttons from x 224 and its name | `vui_header`, `vui_icon` |
| Search | In the strip, 240 × 32, 12 from the right edge and 8 from the top. A cross clears it, Esc leaves it | `vui_search` |
| Column | 216 wide on the left, rows 40 apart from y 70, an icon before each name | `vui_side`, `vui_side_row`, `vui_side_title` |
| Tools | A row at y 52 below the strip, icon and word. Only the icon where there is no room | `vui_tool`, `vui_tool_gap` |
| Groups of settings | A heading over a rounded card | `vui_section`, `vui_card` |
| Menus | One rounded box, with icons or a mark for the current choice | `vui_popup`, `vui_popup_row` |
| Sliders | A thin track in the accent colour with a round white knob | `vui_slider`, `vui_track` |

Writer, Spreadsheet and Database put their ribbon in the strip instead. Full pictures such as Now Playing draw the strip's text over
the picture.

The filled accent row means *selected*. Do not use it for a button that merely stands out. Icons come from `vk_icon`. Add a missing
one there so that every app draws it alike.

Look at each app at half a screen (720 × 900) and a quarter (720 × 450). Leave out the least useful column before names lose their
room. V-Music hides its library there and shows it from the button beside the title. Activity leaves out network, then disk.

## Keep shapes symmetrical

Use [A, Soft curves](balanced-organic.png) as the visual reference. Give each control the same curve at all four corners. Use simple outline icons and keep the workspace quiet.

In Screen Recorder's Screenshot page, compare Area and Full screen side by side. Their tiles should have equal widths and matching insets. Align the icons and text across the pair. Check that the selected delay has equal space above and below it. Repeat at the smallest window size and at laptop scale.

## Check icons at toolbar size

Use [row 01, Refined outlines](icon-styles.png) as the reference. Keep stroke weight visually consistent and use rounded ends and joins. Compare each icon at 44 and 20 logical pixels. At the smaller size, check that the folder tab, the Trash handle and the doorway on the Files Home icon remain clear. Use the original four squares for the desktop Home menu and its Settings preview. Check the shape in a single colour before adding an accent.

## Use colour to show what changed

Keep surfaces neutral across apps. Use the system accent for focus, selections and primary actions. Pair status colours with a label or symbol. In Screen Recorder, check that the selected delay still stands out by its shape and contrast when the accent changes.

## Give familiar actions a stable meaning

The focused control gets the action. Pasting into Writer's Find field edits the query. Pasting into the page edits the document. A dialog owns input while it is open. A single key press should have one effect.

| Intent | Convention | Check |
| --- | --- | --- |
| Switch windows | Alt+Tab, Shift for reverse | Esc cancels the switch and keeps the original window active. |
| Arrange a window | Super with arrow keys | Left and Right snap, Up maximises, Down restores before minimising. |
| Find | Ctrl+F | Focus search in the current app. Make its scope clear, such as a folder, sheet or Settings. |
| Step through matches | Enter and Shift+Enter in document Find | Bring the match into view. In a list of destinations, arrows choose and Enter opens the selected result. |
| Copy, cut, paste | Ctrl+C, Ctrl+X, Ctrl+V where supported | A visible command and its shortcut act on the same selection. Terminal uses Ctrl+Shift+C and Ctrl+Shift+V so programs receive their own keys. |
| Undo and redo | Ctrl+Z, then Ctrl+Shift+Z or Ctrl+Y | One undo reverses one paste, including any text that it replaced. |
| Open, save, save as | Ctrl+O, Ctrl+S, Ctrl+Shift+S in document apps | Changing ribbon tabs leaves these actions available. |
| Cancel | Esc | Dismiss the active menu, dialog, search or gesture. If there is nothing to cancel, keep the window open. |
| Close | Ctrl+W in document apps or Alt+F4 for the window | The close button and keyboard routes protect unsaved work equally. |

## Let work travel between apps

Use Snipping and Writer as the reference task. Take a capture, dismiss Snipping, put the caret in a document and paste. The picture appears there. The user can immediately continue typing. No trip to the Screenshots folder is needed.

- Use the receiving app's existing handling for the content. A pasted PNG and a picture inserted through Files should render, save and export the same way.
- Check that the destination can accept the content before removing a selection. If a limit prevents insertion, explain the limit and leave the work in place.
- Check the saved result. Reopen it without the source app running and verify the content and its position. For Writer, compare the embedded PNG with the original.
- Keep the destination's permissions intact. Test with the access that the real app has.

### Copy to a removable drive

Plug in a USB drive or SSD and open Files. Supported volumes appear under Drives. Click a volume to
browse it, or drag files onto its name to copy them directly. Dragging between volumes copies files
and folders and preserves the originals. Use Cut and Paste for an explicit move. Choose Eject on
each mounted volume before unplugging the drive.

### Drop a file to open it

Drag one file by its name or icon from Files over a visible app window. Compatible native windows show an accent outline. Release to open the file or press Esc to cancel. Leave the original in place. A clean, untitled, empty window can take the file. Keep existing documents and unfinished edits open by starting another window.

| Destination | Accepted files |
| --- | --- |
| Writer | TXT, VXD |
| Spreadsheet | VXS |
| Database | VXB |
| Image Viewer | PNG, JPG, JPEG, WebP |
| V-Music | WAV, FLAC, MP3, Opus in .opus or .ogg |
| V-Media | WAV on the timeline, WAV or .vmedia in an empty window |
| PDF Viewer | PDF |

Files uses its normal Open with rules for access, including the Downloads copy for sandboxed readers. An app that needs a file only while it reads it has `keeps-file = no` in its description. It gets a hidden copy and removes it after reading, as V-Media does (`VWIN_HANDED` in `vwin.h`). Browser file types go through the Chromium launcher when dropped on Chromium. Dropping a picture on Writer does not insert it. Use Paste or Insert > Picture for that.

## Make recovery part of the task

When an action succeeds, show its result where the person was working. When it fails, name the action and explain what they can do next. For example, if a picture exceeds Writer's remaining space, explain the 24 MiB document limit and suggest a smaller picture.

Try closing a changed document, cancelling, then continuing to edit. Also try opening another document over it, declining a file replacement, saving to an unwritable location and exporting to a format that loses content. Check the document, selection, filename and unsaved state after each cancellation or failure.

While a document has unsaved changes its window's title reads *Letter.vxd \* - Writer*. The desktop shell looks for this ending before the computer goes off or restarts, and asks. A new document app keeps the same form, is added to the list in `desktop/vshell/ask.c`, and answers a request to close its window with Cancel, Don't save and Save. *Save first* relies on that question.

## Current gaps and evidence

- [Settings navigation](../tests/vcomp-headless/settings-sidebar.sh) checks all ten destinations, pinned search and the narrow colour editor.
- [Shutting down with unsaved work](../tests/shell/ask.py) opens real document windows with a stand-in for the power service. It checks Cancel, going ahead, Save first with the apps' own dialogs, and the countdown.
- [Escape and close checks](../tests/vcomp-headless/escape.sh) cover both viewers and Snipping. An area capture started from the Snipping window returns there on Esc. A capture started directly by Super+Shift+S ends when cancelled.
- On m61, Writer ignored a PNG offer. The source fix is covered by [the Snipping and Writer test](../tests/vcomp-headless/snip-writer.sh). Run it normally for redo and with `button` for the Paste button after undo. Both check the saved bytes. Reopening and physical laptop checks are separate.
- Empty viewers explain which files to drop. A keyboard Open action in these windows is still missing.
- Writer has its own file dialogs. Spreadsheet and Database share `vdocapp`. Check recovery in all three before consolidating them.
- [File drop checks](../tests/vcomp-headless/file-drop.py) use a private desktop with separate app identities. The Voidix protocol covers drops from Files. General Wayland drag sources remain unsupported.

See [application notes](apps.md) for shortcuts and document tests.
