// //// //// //// //// //// //// //// //// //// //// //// //// //// //// //////
// Project:     M - cross platform e-mail GUI client
// File name:   adb/AdbFrame.h - ADB edit frame interface
// Purpose:     we provide a function to create and show the ADB editor frame
// Author:      Vadim Zeitlin
// Modified by:
// Created:     09.08.98
// CVS-ID:      $Id$
// Copyright:   (c) 1998 Vadim Zeitlin <zeitlin@dptmaths.ens-cachan.fr>
// Licence:     M license
// //// //// //// //// //// //// //// //// //// //// //// //// //// //// //////

#ifndef   _ADBFRAME_H
#define   _ADBFRAME_H

class wxFrame;

/// create the ADB frame if it doesn't exist and show it
extern void ShowAdbFrame(wxFrame *parent);

/// return true if the ADB frame is currently shown
extern bool IsAdbFrameShown();

/// return true if the ADB frame is shown and the entry being edited in it has
/// unsaved changes
extern bool HasAdbFrameUnsavedChanges();

/// reload the books in the ADB frame, if it's shown, after they were changed
/// outside of it, e.g. by synchronization
extern void ReloadAdbFrameBooks();

// add the given address book to the list of address books opened in the ADB
// editor
extern void AddBookToAdbEditor(const String& adbname, const String& provname);

/// return the root path in config for the ADB editor settings
extern String GetAdbEditorConfigPath();

#endif  //_ADBFRAME_H
