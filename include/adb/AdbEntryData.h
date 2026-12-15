///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   include/adb/AdbEntryData.h
// Purpose:     AdbEntryData struct containing all data of an ADB entry
// Author:      Vadim Zeitlin
// Created:     2026-12-15
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#ifndef M_ADB_ADBENTRYDATA_H_
#define M_ADB_ADBENTRYDATA_H_

#include "adb/AdbEntry.h"

#include <vector>

/**
   All the data of an ADB entry.

   This includes both its fields and the data which is not accessible via
   AdbEntry API because it depends on the entry location (its group) or the
   provider (the folders in which its address was collected).
 */
struct AdbEntryData
{
   /// Values of all fields, indexed by AdbField, except AdbField_OtherEMails
   /// which is not used, see emails.
   String fields[AdbField_Max];

   /// Additional e-mail addresses, i.e. all except the primary one.
   std::vector<String> emails;

   /// Entry metadata.
   AdbEntryMetadata meta;

   /// Path of the group containing the entry, empty for the book root.
   String path;

   /// Folders in which the address of this entry was collected.
   std::vector<String> folders;

   bool operator==(const AdbEntryData&) const = default;
};

#endif // M_ADB_ADBENTRYDATA_H_
