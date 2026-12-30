///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   tests/TempDatabase.h
// Purpose:     Helper class for the tests using temporary SQLite database
// Author:      Vadim Zeitlin
// Created:     2026-12-16
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#ifndef M_TESTS_TEMPDATABASE_H_
#define M_TESTS_TEMPDATABASE_H_

#include "MTests.h"

#include "adb/AdbSQLiteStore.h"

#include <wx/filefn.h>
#include <wx/filename.h>

// Temporary database file, removed when the object is destroyed.
class TempDatabase
{
public:
   TempDatabase()
      : m_path(wxFileName::CreateTempFileName("mtests-adb"))
   {
      REQUIRE( !m_path.empty() );

      // Remove the empty file created by CreateTempFileName(), we want to
      // check that the database is created if it doesn't exist.
      wxRemoveFile(m_path);
   }

   ~TempDatabase()
   {
      for ( const char* suffix : { "", "-wal", "-shm" } )
      {
         const String path = m_path + suffix;
         if ( wxFileExists(path) )
            wxRemoveFile(path);
      }
   }

   const String& GetPath() const { return m_path; }

   std::shared_ptr<AdbSQLiteStore> Open() const
   {
      auto store = AdbSQLiteStore::Open(m_path);
      REQUIRE( store );
      return store;
   }

private:
   const String m_path;
};

#endif // M_TESTS_TEMPDATABASE_H_
