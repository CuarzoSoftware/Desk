#ifndef MENUBAR_H
#define MENUBAR_H

#include <Core/Types.h>
#include <CZ/Marco/MCommands.h>

/**
 * @brief The desktop's commands: its menus in the global menu bar, modeled after Finder's, and
 *        their shortcuts (⌃ = Ctrl), which also work from the keyboard while the desktop has focus.
 *
 * The compositor shows them while no window is active (e.g. after clicking the desktop, see
 * FolderWindow for the windows'). They act on the desktop of the primary screen: its selection,
 * icons and background.
 *
 * - **File**: New Window, New Folder, Open, Open With, Get Info, Move to Trash, Eject, Set Desktop Picture
 * - **Edit**: Cut, Copy, Paste (files, see Desk::copyFiles()), Select All (Undo and Redo disabled)
 * - **View**: Sort By (Name, Kind, Size, Custom), Clean Up, icon size, desktop picture options
 * - **Go**: the user folders, Computer and Trash
 */
class MenuBar final
{
public:
    MenuBar() noexcept;
    CZ::MCommands commands;
};

#endif // MENUBAR_H
