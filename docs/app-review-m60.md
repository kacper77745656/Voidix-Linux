# Voidix app review · m60

The old desktop made every command compete for the same strip of pixels. Writer gave New as much space as Find and gave the current document no space in the header at all. Spreadsheet hid the file tools when Formulas opened. Database put about 1,200 pixels of controls into a window allowed to shrink to 880. Those are failures of navigation, even when the colours and spacing match.

[Compare the three ribbons and Personalisation in the packaged apps](../tests/results/2026-12-18-m60/ribbons-and-settings.png)

## What to try

- In Writer, apply a heading with one click or Ctrl+Alt+1, 2 or 3. Under Review, jump between headings. Try Ctrl+H to replace text.
- In Spreadsheet, select a range and use Insert for a chart or Formulas for AutoSum. Ctrl+F searches visible rows, including formulas and their results. Enter advances, Shift+Enter goes back and Escape closes Find. Ctrl+G goes directly to a cell or range.
- In Database, use Create to make a table, Design to set field types and defaults, and Form to enter records. Save applies a valid design and saves the file. View lets you return to all records after filtering.
- In all three, File has New, Open, Save as and export. Ctrl+S saves, Ctrl+Shift+S saves a copy under a new name, Ctrl+Z undoes, Ctrl+Y or Ctrl+Shift+Z redoes and Ctrl+W closes with the app's normal unsaved-change check.
- In Settings, open Personalisation and switch between Bar, Colours, Windows and Wallpaper. The Writer paper setting lives under Colours. Disk password controls are under Power and security → Security.
- In Files, select several items to see the selection count. In Activity, click a column twice to reverse its order, or use F5 to refresh. In Terminal, Ctrl+Shift+T opens a tab, Ctrl+Tab cycles tabs and Ctrl+Shift+W ends the current session immediately.
- In Snipping, choose a delay before selecting the capture mode. Escape cancels a countdown or selection. In either viewer, F fits the document and 1 shows actual size. Space and Shift+Space step through a PDF.

## What still gets in the way

These are recommendations for further work, in priority order.

1. **Office files still travel mostly one way.** Exporting a report to Word or a budget to Excel does little for someone who needs to edit a colleague's file. Test import against a small corpus of real documents before promising compatibility. Warn about unsupported content before saving.
2. **Writer lacks page layout.** The continuous writing surface gives no reliable answer to where a page ends. Add page boundaries, margins and print preview, then tables and inline images. Test by producing a two-page letter with a table and checking its exported layout.
3. **Spreadsheet has one sheet.** A budget with a separate assumptions sheet is impossible. Add named sheets and cross-sheet references together, with tests for renaming, undo and export. The current chart choices also share one icon. Give each a recognisable preview.
4. **Database is a table editor.** Saved filters cannot answer which customers have unpaid invoices across two tables. Start with keys, relationships and a simple joined query. A report designer can wait.
5. **Settings still explains too much.** Several notes repeat their labels. Replace redundant descriptions with previews or examples and add search that takes a user directly to a control. Check the narrow Apps permissions table first.
6. **Files and the viewers still have a broken handoff.** A user can open a file from Files but cannot drag it between windows. The compositor currently cancels the drag. Treat that as shared desktop work. The viewers also need a useful Open action when launched empty.
7. **Space matters.** The full ribbon takes 184 logical pixels. On a 420-pixel-high window, Writer has only 208 left for the document before Find opens. Test an optional collapse control. Keep the slim utility headers, particularly in Terminal, where every extra row costs output space.

The shared ribbon is a first step. Writer still owns separate file-dialog code, while Spreadsheet and Database share vdocapp. Consolidate them only after tests cover unsaved changes, replacement, export errors and plain-text formatting loss.
