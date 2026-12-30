# Desk

<p align="left">
  <a href="https://github.com/CuarzoSoftware/Desk/blob/main/LICENSE">
    <img src="https://img.shields.io/badge/license-LGPLv2.1-blue.svg" alt="Desk is released under the LGPLv2.1 license." />
  </a>
  <a href="https://github.com/CuarzoSoftware/Desk">
    <img src="https://img.shields.io/badge/version-0.1.0-brightgreen" alt="Current Desk version." />
  </a>
</p>

> This project is part of the [Cuarzo Framework](https://cuarzosoftware.github.io/CuarzoSoftware/). Follow the instructions there to build and install it.

Desktop for Cuarzo OS, built on Marco (Wayland layer shell). It has three jobs:

- **Background:** a picture or a solid color on every screen. The surface sits on the background
  layer, covers the whole screen and is always fully opaque.
- **Desktop icons:** the files in the desktop folder (`XDG_DESKTOP_DIR`, `~/Desktop` by default)
  and the connected disks, shown on the primary screen like the macOS Finder desktop.
- **Folder windows:** opening a folder or a disk shows its files in a window, like a Finder window.

## Desktop icons

- Icons fill a grid column by column from the top-right corner. Disks come first, then the files
  sorted by name.
- Pictures show thumbnails. Launchers (`.desktop` files) show their app's name and icon.
- Select icons with a click, Ctrl/Shift+click or a rubber band. Ctrl+A selects all and Escape
  clears the selection.
- Double click (or Enter) opens the selection with its default apps. Defaults come from
  `mimeapps.list` and the installed apps' MIME types. For example, a photo opens in the photo viewer.
- Drag icons to another cell to move them. Positions are remembered. Drag them onto other apps to
  hand them the files.
- AppImages show the logo of their app (it needs `unsquashfs`), and open like any other app. The
  first time, if the file isn't allowed to run yet, Desk asks before opening it.
- Drop a picture of a web page on the desktop, a folder or a folder window to save it there as a file. It works with
  Voyager, Chromium and other apps that offer the picture itself.
- Right click an icon for Open, Open With, Set Desktop Picture, Move to Trash or Eject. Folders and
  disks also have Launch Terminal from Here.
- Right click the desktop for New Folder, the background options, Clean Up, Open Desktop Folder or
  Launch Terminal from Here.
- Disks (USB sticks, memory cards…) are mounted when they're connected, or at login. Not the internal
  ones, nor encrypted disks.
- The desktop refreshes when the folder changes or a disk is mounted or unmounted.

## Folder windows

Folders and disks opened from the desktop, the dock's Desk tile or the Go menu open in a window:

- A sidebar with **Favorites** (home, Desktop, Documents, Downloads, Pictures, Music, Videos) and
  **Locations** (the system disk and the mounted disks; removable ones have an eject button).
- The files as icons (pictures show thumbnails), with the number of items and the free space below.
- Double click a folder to open it in the same window (Ctrl+double click: a new window). Other files
  open with their default apps. Back and forward go through the folders shown before.
- Right click for Open, Open With, Set Desktop Picture, Move to Trash, New Folder or Show Hidden Files.
- Right click a folder, or a window's background, for **Launch Terminal from Here**: the default
  terminal, chosen in System Settings (General).
- The **search field** at the toolbar's right (⌃F, or **File > Find**) finds the files whose names
  contain what you type, in the folder and all its subfolders. Matches appear as they're found,
  closest folders first, and work like any other file (open, drag, rename, trash). Clear the field
  or press Escape to see the folder again. Going to another folder ends the search.
- Keyboard (⌃ = Ctrl): arrows select, Enter or ⌃↓ opens, ⌃↑ or Backspace goes to the enclosing
  folder, ⌃[ / ⌃] (or Alt+←/→) go back and forward, ⌃A selects all, Delete or ⌃⌫ moves to the trash,
  ⌃⇧N creates a folder, ⌃H shows hidden files, ⌃N opens another window, ⌃W closes it. ⌃⇧H, ⌃⇧D,
  ⌃⇧O, ⌃⇧L and ⌃⇧C go to Home, Desktop, Documents, Downloads and the system disk.
- The **Trash** (the dock's trash tile, or **Go > Trash**) is shown in a window too. Its **Empty**
  button deletes everything in it for good, after asking.
- The window follows the folder's changes. If the folder goes away (deleted, its disk ejected), it
  shows the closest folder that still exists.

### Views

The toolbar's pop-up button, the **View** menu or ⌃1 to ⌃4 choose how a window shows its files. New
windows open in the last one chosen.

- **Icons** and **List**.
- **Columns:** the folder you select opens in the next column, and a file shows a preview with its
  details. ← and → go from column to column.
  - Drag the line between two columns to resize the left one, or hold Alt to resize all of them.
  - Double click the line to fit the longest name. Right click it for the same with all the columns.
  - Drop files in any column, or in a folder of it.
  - Searching shows the matches as a list.
- **Gallery:** the selected file, large, over a strip with the thumbnails of the others, and its
  details at the right. ← and → go through them.
  - Drag the line before the details to resize them, or double click it for the default width.

File choosers only have icons and the list.

Below the files, in every view:

- **Path bar:** the route from the disk to the folder, and the file selected. Click a folder
  to go to it, right click it for its menu, or drop files into it. Show or hide it with ⌃⌥P.
- **Status bar:** how many items there are, how many are selected, and the space available. Show or
  hide it with ⌃/.

## View Options

⌃J (Ctrl+J), **View > Show View Options** or the right click menu shows how the files are shown, like
Finder's. It follows the window you're on, and changes are seen right away.

- **The desktop** has its own options: sort order, icon size, grid spacing, text size, label position
  (below or at the right of the icon), item info (a folder's items, a picture's size, a disk's free
  space) and previews.
- **Folders as icons** have the same ones and a background: a color or a picture.
- **Folders as a list:** icon and text sizes, the columns shown, relative dates, folder sizes
  (**Calculate all sizes**) and previews.
- **Folders as columns:** sort order, text size, icons, previews and the preview column. They're the
  same for every folder.
- **Folders as a gallery:** sort order, thumbnail size, previews, file names and the preview column.
- **Always open in icon/list/column/gallery view** keeps a folder in that view. **Browse in** does it for the
  folders in it too.

What you change is only for that folder. **Use as Defaults** makes it the options of every folder
without its own. File choosers aren't affected.

## Copying files

Copies (pasting, dropping files on another disk…) that take longer than a moment are shown in a window
with their progress, the time left and a button to **cancel** them: the item being copied is deleted,
those already copied stay. Copies keep their modification date.

If there's an item with the same name, copying and moving ask what to do before starting:

| Button        | What it does |
|---------------|--------------|
| **Keep Both** | The new one gets another name: `Notes 2.txt`. |
| **Replace**   | The one there is deleted, once the new one is complete: it stays if the copy fails or is cancelled. |
| **Merge**     | Only folders: adds what the folder doesn't have. The files already in it stay. |
| **Skip**      | Leaves this item out (if there are several). |
| **Stop**      | Nothing is copied nor moved. |

*Apply to All* does the same with the rest. Replacing all files doesn't replace folders: those are asked about apart.

## Archives

Opening an archive expands it next to it, like macOS's Archive Utility: a single item as it is, several
in a folder named after the archive. Right click for **Expand** too, **Compress** (into a ZIP) or
**Compress As…**, which asks for the name, the format and how much to compress.

- **Expands** ZIP, 7-Zip, RAR, TAR (gzip, bzip2, XZ, Zstandard, LZ4, lzip…), CAB, LHA, cpio and XAR, and
  single compressed files (e.g. `notes.txt.gz`). Passwords are asked for (only ZIPs' are supported).
- **Compresses** into ZIP, 7-Zip and TAR with gzip, XZ, Zstandard or bzip2.
- What takes longer than a moment is shown in a window, with its progress, the time left and a button
  to **cancel** it. Closing the window doesn't stop it.
- Existing files are never replaced ("Photos 2"), and cancelled or failed ones leave nothing behind.
- If nothing can be written next to the archive (e.g. it's on a read only disk), it's expanded on the
  desktop.

Another app can be the default for them (**Get Info > Open with > Change All…**).

## Get Info

⌃I (Ctrl+I), **File > Get Info** or the right click menu shows the info of the selected files,
folders or disks, each in its own window, like Finder's. With nothing selected it's the folder
shown (or the desktop folder). Other apps can ask for it too
(`org.freedesktop.FileManager1.ShowItemProperties`).

- **General:** kind, size (folders are added up in the background), where, created and modified.
  **Locked** removes its write permissions.
- **More Info:** last opened, a picture's dimensions, a link's original, a disk's format and space.
- **Name & Extension:** type another name and press Enter to rename it.
- **Open with:** choose an app and click **Change All…** to make it the default for every file of
  that type.
- **Preview** and **Sharing & Permissions** (what the owner, the group and everyone can do).

Click a section's title to collapse or expand it: the window remembers them (`[Info] Collapsed` in
the settings).

## Portals

Desk is the backend of two xdg-desktop-portal interfaces (`data/cz-desk.portal`, chosen in
`cuarzo-portals.conf`):

- **FileChooser:** apps' Open and Save dialogs.
- **Wallpaper:** apps' "Set as Wallpaper" (`SetWallpaperURI`). Local pictures (`file://`) become
  the desktop picture. With `show-preview`, a dialog over the app's window shows the picture and
  asks first. Only the desktop has a picture: `set-on=lockscreen` fails.

## Settings

Settings are stored in `$XDG_CONFIG_HOME/cz-desk/desk.conf` (`~/.config/cz-desk/desk.conf` by
default). The file is watched, so edits apply right away.

```ini
[Background]
Picture=/home/user/Pictures/beach.jpg
UsePicture=true
Fit=Cover
Color=#1F4E79

[Icons]
Size=64
```

- `Fit` sets how the picture fills the screen:
  - `Cover` fills the screen and crops what doesn't fit.
  - `Contain` shows the whole picture, with the color around it.
  - `Fill` stretches the picture.
- `Color` is the background color. It also shows around a `Contain` picture.

The options of **View Options** are in `[Icons]` (the desktop), `[IconView]`, `[ListView]` and
`[GalleryView]` (the defaults of folder windows), `[ColumnView]` (every folder's) and a `[Folder …]` section for each folder with its own.

The `[Positions]` section holds the cells of the icons you moved. Desk writes it.

## Requirements

- A compositor with `wlr-layer-shell`.
- `shared-mime-info`, for file types.
- UDisks (`udisks2`), to mount the disks that are connected and to eject them.
- `libarchive` (3.6 or later), for archives.

## License

Released under the GNU Lesser General Public License v2.1. See [LICENSE](LICENSE).
