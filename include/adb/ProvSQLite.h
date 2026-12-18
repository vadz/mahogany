///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   include/adb/ProvSQLite.h
// Purpose:     Functions giving access to the SQLite ADB provider internals
// Author:      Vadim Zeitlin
// Created:     2026-12-16
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#ifndef M_ADB_PROVSQLITE_H_
#define M_ADB_PROVSQLITE_H_

#include "adb/AdbSQLiteStore.h"

/// The name of the SQLite ADB provider.
constexpr const char* SQLITE_ADB_PROVIDER_NAME = "SQLiteDataProvider";

/**
   Return the store containing all the SQLite address books.

   The database is created if it doesn't exist yet. Returns nullptr if it
   couldn't be opened or created, the error is logged in this case.
 */
std::shared_ptr<AdbSQLiteStore> GetSQLiteAdbStore();

/**
   Return the store containing all the SQLite address books if it exists.

   This is the same as GetSQLiteAdbStore() but returns nullptr without
   creating the database if it doesn't exist yet.
 */
std::shared_ptr<AdbSQLiteStore> GetExistingSQLiteAdbStore();

#endif // M_ADB_PROVSQLITE_H_
