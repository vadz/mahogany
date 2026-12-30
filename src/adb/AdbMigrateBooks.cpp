///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   adb/AdbMigrateBooks.cpp
// Purpose:     Importing all .adb books into the SQLite store
// Author:      Vadim Zeitlin
// Created:     2026-12-16
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

// ============================================================================
// declarations
// ============================================================================

// ----------------------------------------------------------------------------
// headers
// ----------------------------------------------------------------------------

#include "Mpch.h"

#ifndef USE_PCH
#  include "Mcommon.h"
#  include "MApplication.h"
#  include "Mdefaults.h"
#  include "Profile.h"
#  include "strutil.h"

#  include <wx/log.h>
#  include <wx/frame.h>
#endif // USE_PCH

#include "Address.h"
#include "MFolder.h"
#include "pointers.h"
#include "sysutil.h"

#include "gui/wxMDialogs.h"

#include "adb/AdbBook.h"
#include "adb/AdbDataProvider.h"
#include "adb/AdbFrame.h"
#include "adb/AdbManager.h"
#include "adb/AdbMigrate.h"
#include "adb/AdbSyncMail.h"
#include "adb/ProvSQLite.h"

#include <wx/confbase.h>
#include <wx/filename.h>
#include <wx/utils.h>

#include <algorithm>

// ----------------------------------------------------------------------------
// options we use here
// ----------------------------------------------------------------------------

extern const MOption MP_AUTOCOLLECT_ADB;
extern const MOption MP_AUTOCOLLECT_IGNORE;
extern const MOption MP_AUTOCOLLECT_IGNORE_GENERATED;
extern const MOption MP_ADB_IMPORT_OFFERED;

// ----------------------------------------------------------------------------
// constants
// ----------------------------------------------------------------------------

namespace
{

// The names of the ADB editor (and AdbManager) config entries containing the
// list of the books and their providers.
const char* const CONFIG_BOOKS = "AddressBooks";
const char* const CONFIG_PROVIDERS = "Providers";

} // anonymous namespace

// ----------------------------------------------------------------------------
// private classes
// ----------------------------------------------------------------------------

namespace
{

// The default value of MP_AUTOCOLLECT_ADB before SQLite books were added.
const char* const OLD_DEFAULT_AUTOCOLLECT_BOOK = "autocollect.adb";

// Return the full path of the .adb book with the given name, as used by the
// old provider.
String GetFullAdbPath(const String& name)
{
   if ( wxIsAbsolutePath(name) )
      return name;

   String path;
   path << mApplication->GetLocalDir() << DIR_SEPARATOR << name;
   return path;
}

// Return the names of the books used for autocollection, which can be set
// globally or for individual folders.
class AutocollectBooksCollector : public MFolderTraversal
{
public:
   explicit AutocollectBooksCollector(wxArrayString& names)
      : m_names(names)
   {
   }

   bool OnVisitFolder(const wxString& folderName) override
   {
      Profile_obj profile(folderName);
      if ( profile->HasEntry(MP_AUTOCOLLECT_ADB) )
      {
         const String name = profile->readEntry(MP_AUTOCOLLECT_ADB, "");
         if ( !name.empty() && m_names.Index(name) == wxNOT_FOUND )
            m_names.Add(name);
      }

      return true;
   }

private:
   wxArrayString& m_names;
};

// Change the autocollect book for the folders using one of the migrated
// books.
class AutocollectBooksUpdater : public MFolderTraversal
{
public:
   using GetNewName = std::function<String (const String&)>;

   explicit AutocollectBooksUpdater(const GetNewName& getNewName)
      : m_getNewName(getNewName)
   {
   }

   bool OnVisitFolder(const wxString& folderName) override
   {
      Profile_obj profile(folderName);
      if ( profile->HasEntry(MP_AUTOCOLLECT_ADB) )
      {
         const String name = profile->readEntry(MP_AUTOCOLLECT_ADB, "");
         const String newName = m_getNewName(name);
         if ( !newName.empty() )
            profile->writeEntry(MP_AUTOCOLLECT_ADB, newName);
      }

      return true;
   }

private:
   const GetNewName m_getNewName;
};

// An .adb book to migrate.
struct OldBook
{
   // Full path of the book file.
   String path;

   // The name of the SQLite book to migrate it to.
   String newName;

   // True if this book is used for autocollection.
   bool isAutocollect = false;
};

// The class doing the migration.
class AdbBooksMigrator
{
public:
   explicit AdbBooksMigrator(wxFrame *parent);

   // Do the migration, return true if it was done successfully.
   bool Run(AdbMigrateCaller caller);

private:
   // Add the book with the given name, as used in the configuration, to
   // m_books if it is an existing .adb book.
   void AddBook(const String& name, bool isAutocollect);

   // Find the book with the given name among m_books.
   const OldBook *FindBook(const String& name) const;

   // Return the name of the SQLite book to use for the book with the given
   // name if it was migrated or an empty string otherwise.
   String GetNewName(const String& name) const;

   // Migrate the given book.
   bool MigrateBook(AdbSQLiteStore& store, const OldBook& oldBook);

   // Update the configuration to use the new books.
   void UpdateConfig();

   // Create the SQLite books to import into if they don't exist yet and
   // synchronize them with the server.
   bool SyncBeforeImport(AdbSQLiteStore& store);

   // Return the names of the SQLite books to import into.
   std::vector<String> GetNewNames() const;

   wxFrame * const m_parent;

   RefCounter<AdbDataProvider> m_provider;

   // The books to migrate.
   std::vector<OldBook> m_books;

   // The list of the books and their providers from the config.
   wxArrayString m_configBooks,
                 m_configProviders;

   // Statistics for all books.
   AdbMigrateStats m_stats;

   // Number of entries processed so far.
   size_t m_numEntries = 0;

   // Progress indicator, only exists during the migration.
   std::unique_ptr<MProgressInfo> m_progress;
};

} // anonymous namespace

// ============================================================================
// implementation
// ============================================================================

// ----------------------------------------------------------------------------
// AdbBooksMigrator
// ----------------------------------------------------------------------------

AdbBooksMigrator::AdbBooksMigrator(wxFrame *parent)
                : m_parent(parent),
                  m_provider(AdbDataProvider::GetProviderByName(
                                 OLD_ADB_PROVIDER_NAME))
{
}

void AdbBooksMigrator::AddBook(const String& name, bool isAutocollect)
{
   if ( name.empty() )
      return;

   const String path = GetFullAdbPath(name);

   for ( auto& book : m_books )
   {
      if ( sysutil_compare_filenames(book.path, path) )
      {
         if ( isAutocollect )
            book.isAutocollect = true;
         return;
      }
   }

   // Don't try to open the books which don't exist, the old provider would
   // create them.
   if ( !wxFileExists(path) )
      return;

   OldBook book;
   book.path = path;
   book.isAutocollect = isAutocollect;

   // Use the file name as the name of the new book, but make sure it is
   // unique if there are several files with the same name in different
   // directories.
   String baseName = wxFileName(path).GetName();
   if ( baseName.empty() )
      baseName = "addressbook";

   book.newName = baseName;
   for ( int n = 2; ; n++ )
   {
      const auto sameName = [&book](const OldBook& other)
      {
         return other.newName.IsSameAs(book.newName, false);
      };

      if ( std::none_of(m_books.begin(), m_books.end(), sameName) )
         break;

      book.newName = String::Format("%s-%d", baseName, n);
   }

   m_books.push_back(book);
}

const OldBook *AdbBooksMigrator::FindBook(const String& name) const
{
   if ( name.empty() )
      return nullptr;

   const String path = GetFullAdbPath(name);
   for ( const auto& book : m_books )
   {
      if ( sysutil_compare_filenames(book.path, path) )
         return &book;
   }

   return nullptr;
}

String AdbBooksMigrator::GetNewName(const String& name) const
{
   const OldBook * const book = FindBook(name);
   return book ? book->newName : String();
}

bool AdbBooksMigrator::MigrateBook(AdbSQLiteStore& store,
                                   const OldBook& oldBook)
{
   RefCounter<AdbBook> book(m_provider->CreateBook(oldBook.path));
   if ( !book )
   {
      wxLogError(_("Failed to open the address book \"%s\"."), oldBook.path);
      return false;
   }

   AdbMigrateOptions options;
   if ( oldBook.isAutocollect )
   {
      options.autocollectBook = true;

      const String ignoreList = READ_APPCONFIG_TEXT(MP_AUTOCOLLECT_IGNORE);
      const wxArrayString ignore = strutil_restore_array(ignoreList);
      const bool ignoreGenerated =
         READ_APPCONFIG_BOOL(MP_AUTOCOLLECT_IGNORE_GENERATED);

      options.ignoreAddress = [ignore, ignoreGenerated](const String& email)
      {
         return (!ignore.empty() && Address::IsInList(ignore, email)) ||
                  (ignoreGenerated && Address::LooksAutoGenerated(email));
      };
   }

   return AdbMigrateBook(store, *book, oldBook.newName, options, m_stats,
                         [this]()
                         {
                           if ( ++m_numEntries % 100 == 0 )
                           {
                              m_progress->SetValue(m_numEntries);
                           }
                         });
}

void AdbBooksMigrator::UpdateConfig()
{
   // Replace the old books with the new ones in the list of books.
   wxArrayString books = m_configBooks,
                 providers = m_configProviders;
   AdbMigrateBookList(books, providers, [this](const String& name)
                                        {
                                          return GetNewName(name);
                                        });

   const String autocollectName = READ_APPCONFIG_TEXT(MP_AUTOCOLLECT_ADB);
   const String autocollectNewName = GetNewName(autocollectName);

   // If there are no books in the list, the ADB editor shows the autocollect
   // book, so add it explicitly.
   if ( books.empty() && !autocollectNewName.empty() )
   {
      books.push_back(autocollectNewName);
      providers.push_back(SQLITE_ADB_PROVIDER_NAME);
   }

   wxConfigBase * const conf = mApplication->GetProfile()->GetConfig();
   conf->SetPath(GetAdbEditorConfigPath());
   SaveArray(conf, books, CONFIG_BOOKS);
   SaveArray(conf, providers, CONFIG_PROVIDERS);

   // Use the new books for autocollection too.
   if ( !autocollectNewName.empty() )
   {
      mApplication->GetProfile()->writeEntry(MP_AUTOCOLLECT_ADB,
                                             autocollectNewName);
   }

   AutocollectBooksUpdater updater([this](const String& name)
                                   {
                                     return GetNewName(name);
                                   });
   updater.Traverse();

   // Forget about the old books, AdbManager will load the new ones from the
   // updated list when they are needed.
   AdbManager_obj manager;
   if ( manager )
      manager->ClearCache();
}

std::vector<String> AdbBooksMigrator::GetNewNames() const
{
   std::vector<String> names;
   names.reserve(m_books.size());
   for ( const auto& book : m_books )
      names.push_back(book.newName);

   return names;
}

bool AdbBooksMigrator::SyncBeforeImport(AdbSQLiteStore& store)
{
   // Downloading the entries already uploaded from another machine before
   // importing allows the import to merge the entries into them, using the
   // e-mail addresses, and to only change the entries if they really differ,
   // instead of uploading all the entries again and merging them by name
   // during the synchronization.
   for ( const auto& book : m_books )
   {
      if ( !store.FindBook(book.newName) && !store.CreateBook(book.newName) )
         return false;
   }

   return AdbSyncBooks(m_parent, GetNewNames());
}

bool AdbBooksMigrator::Run(AdbMigrateCaller caller)
{
   const bool atStartup = caller == AdbMigrateCaller::Startup;
   if ( atStartup )
   {
      if ( READ_APPCONFIG_BOOL(MP_ADB_IMPORT_OFFERED) )
         return false;

      // Don't offer importing the books if they had been already imported
      // or added from the server.
      if ( const auto store = GetExistingSQLiteAdbStore() )
      {
         if ( !store->GetBookNames().empty() )
            return false;
      }

      // This is not supposed to happen as the editor is shown after calling
      // this function at startup, but check for it just in case.
      if ( IsAdbFrameShown() )
         return false;
   }

   if ( !m_provider )
   {
      wxLogError(_("Provider for the old address books not found."));
      return false;
   }

   // Collect all the books to migrate: those in the list of books used by
   // the ADB editor and for address expansion and those used for
   // autocollection, which are not necessarily in this list.
   wxConfigBase * const conf = mApplication->GetProfile()->GetConfig();
   conf->SetPath(GetAdbEditorConfigPath());
   RestoreArray(conf, m_configBooks, CONFIG_BOOKS);
   RestoreArray(conf, m_configProviders, CONFIG_PROVIDERS);

   for ( size_t n = 0; n < m_configBooks.size(); n++ )
   {
      const String provider = n < m_configProviders.size()
                                 ? m_configProviders[n]
                                 : String();
      if ( provider.empty() || provider == OLD_ADB_PROVIDER_NAME )
         AddBook(m_configBooks[n], false /* not autocollect */);
   }

   wxArrayString autocollectBooks;
   autocollectBooks.Add(READ_APPCONFIG_TEXT(MP_AUTOCOLLECT_ADB));

   // The default autocollect book used to be an old book, so import it too
   // if the default is used, as otherwise it wouldn't be imported because
   // the default is now an SQLite book.
   if ( !mApplication->GetProfile()->HasEntry(
            GetOptionName(MP_AUTOCOLLECT_ADB)) )
   {
      autocollectBooks.Add(OLD_DEFAULT_AUTOCOLLECT_BOOK);
   }

   AutocollectBooksCollector collector(autocollectBooks);
   collector.Traverse();

   for ( const auto& name : autocollectBooks )
      AddBook(name, true /* autocollect */);

   // After a previous import, the books used for autocollection are the
   // SQLite ones, but the old books imported into them must still be handled
   // as autocollect books if they are imported again.
   for ( auto& book : m_books )
   {
      const auto sameName = [&book](const String& name)
      {
         return name.CmpNoCase(book.newName) == 0;
      };

      if ( std::any_of(autocollectBooks.begin(), autocollectBooks.end(),
                       sameName) )
      {
         book.isAutocollect = true;
      }
   }

   if ( m_books.empty() )
   {
      if ( !atStartup )
         MDialog_Message(_("There are no address books to import."), m_parent);
      return false;
   }

   String list;
   for ( const auto& book : m_books )
      list << "    " << book.path << '\n';

   const bool sync = AdbIsSyncConfigured();

   String question;
   if ( atStartup )
   {
      // Only offer this once, whatever the answer.
      mApplication->GetProfile()->writeEntry(MP_ADB_IMPORT_OFFERED, 1l);

      question << _("Address books are now stored in a local database, "
                    "which can also be synchronized with a server, and the "
                    "address books in the old format need to be imported "
                    "into it to be used.\n"
                    "\n"
                    "You will be asked about this only once, but you can "
                    "always import them later using \"Book|Import old "
                    "address books\" command of the address book editor.\n"
                    "\n");
   }

   question += String::Format
                     (
                        _("The following address books will be imported "
                          "into the local database:\n"
                          "\n"
                          "%s"
                          "\n"
                          "The original files won't be modified and the "
                          "program settings will be changed to use the "
                          "imported address books only if the import "
                          "succeeds.\n"
                          "\n"),
                        list
                     );

   if ( sync )
   {
      question << _("As address books synchronization is configured, the "
                    "address books will be synchronized with the server "
                    "before importing them, to merge the imported entries "
                    "with the existing ones, and after it, to upload the "
                    "changes.\n"
                    "\n");
   }

   question << _("Continue?");

   if ( !MDialog_YesNoDialog(question, m_parent, _("Import address books")) )
      return false;

   const auto store = GetSQLiteAdbStore();
   if ( !store )
      return false;

   if ( sync && !SyncBeforeImport(*store) )
   {
      wxLogError(_("The address books were not imported because they "
                   "couldn't be synchronized with the server."));
      return false;
   }

   bool ok = true;
   {
      wxBusyCursor busyCursor;

      m_progress = std::make_unique<MProgressInfo>
                   (
                     m_parent,
                     _("Importing address book entries..."),
                     _("Importing address books")
                   );

      for ( const auto& book : m_books )
      {
         if ( !MigrateBook(*store, book) )
         {
            wxLogError(_("Importing the address book \"%s\" failed."),
                       book.path);
            ok = false;
            break;
         }
      }

      m_progress.reset();
   }

   if ( !ok )
   {
      wxLogError(_("The program settings were not changed and still use "
                   "the old address books."));
      return false;
   }

   UpdateConfig();

   if ( sync && !AdbSyncBooks(m_parent, GetNewNames()) )
   {
      wxLogWarning(_("The imported address books couldn't be uploaded to "
                     "the server, this will be retried during the next "
                     "synchronization."));
   }

   String msg;
   msg << _("The address books were imported into the local database.")
       << "\n\n"
       << String::Format(_("Address books imported: %zu"), m_books.size())
       << '\n'
       << String::Format(_("Entries added: %zu"), m_stats.added)
       << '\n'
       << String::Format(_("Entries merged with the existing ones: %zu"),
                         m_stats.merged)
       << '\n'
       << String::Format(_("Entries without addresses skipped: %zu"),
                         m_stats.skipped)
       << '\n'
       << String::Format(_("Ignored addresses removed: %zu"),
                         m_stats.removedAddresses);

   MDialog_Message(msg, m_parent, _("Import address books"));

   return true;
}

// ----------------------------------------------------------------------------
// public API
// ----------------------------------------------------------------------------

bool AdbMigrateBooks(wxFrame *parent, AdbMigrateCaller caller)
{
   AdbBooksMigrator migrator(parent);
   return migrator.Run(caller);
}
