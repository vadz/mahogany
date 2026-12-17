///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   adb/AdbMigrate.cpp
// Purpose:     Functions for migrating the .adb books to the SQLite store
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

#  include <wx/intl.h>
#endif // USE_PCH

#include "adb/AdbBook.h"
#include "adb/AdbMigrate.h"
#include "adb/ProvSQLite.h"

#include "pointers.h"

#include <wx/arrstr.h>
#include <wx/datetime.h>
#include <wx/filename.h>

#include <algorithm>
#include <unordered_set>

// ----------------------------------------------------------------------------
// constants
// ----------------------------------------------------------------------------

namespace
{

// The comment added by the old autocollect code, see Collect.cpp. It was
// translated, so it can be in the current language too.
const char* const AUTOCOLLECT_COMMENT =
   gettext_noop("This entry was automatically added on %s.");

} // anonymous namespace

// ============================================================================
// implementation
// ============================================================================

namespace
{

// Parse the date in the autocollect comment, written using strftime() with
// "%d/%b/%Y %H:%M:%S" format.
std::optional<time_t> ParseAutocollectDate(const String& date)
{
   // wxDateTime::ParseFormat() only recognizes the month names in the current
   // language, but they could have been written in English too, so find the
   // month ourselves.
   const size_t posMonth = date.find('/');
   if ( posMonth == String::npos )
      return std::nullopt;

   const size_t posYear = date.find('/', posMonth + 1);
   if ( posYear == String::npos )
      return std::nullopt;

   const String
      monthName = date.substr(posMonth + 1, posYear - posMonth - 1);

   wxDateTime::Month month;
   for ( month = wxDateTime::Jan;
         month != wxDateTime::Inv_Month;
         wxNextMonth(month) )
   {
      const auto abbr = wxDateTime::Name_Abbr;
      const String english = wxDateTime::GetEnglishMonthName(month, abbr);
      const String local = wxDateTime::GetMonthName(month, abbr);
      if ( !monthName.CmpNoCase(english) || !monthName.CmpNoCase(local) )
         break;
   }

   if ( month == wxDateTime::Inv_Month )
      return std::nullopt;

   const String numeric = date.substr(0, posMonth + 1) +
                          String::Format("%02d", month + 1) +
                          date.substr(posYear);

   wxDateTime dt;
   String::const_iterator end;
   if ( !dt.ParseFormat(numeric, "%d/%m/%Y %H:%M:%S", &end) ||
         end != numeric.end() )
   {
      return std::nullopt;
   }

   return dt.GetTicks();
}

// If the comment is the one added by the old autocollect code, return the
// date from it.
std::optional<time_t> ParseAutocollectComment(const String& comment)
{
   const String english(AUTOCOLLECT_COMMENT);
   const String translated = wxGetTranslation(english);

   for ( const String& format : { english, translated } )
   {
      const size_t pos = format.find("%s");
      if ( pos == String::npos )
         continue;

      const String prefix = format.substr(0, pos);
      const String suffix = format.substr(pos + 2);

      if ( comment.length() <= prefix.length() + suffix.length() ||
            !comment.StartsWith(prefix) ||
             !comment.EndsWith(suffix) )
      {
         continue;
      }

      const String date = comment.substr(prefix.length(),
                                         comment.length() -
                                          prefix.length() -
                                           suffix.length());
      if ( const auto t = ParseAutocollectDate(date) )
         return t;
   }

   return std::nullopt;
}

// The old code stored the entries with slashes in their names in subgroups,
// as the slashes were interpreted as path separators: remove these subgroups
// from the entry path.
void RemoveNameComponentsFromPath(AdbEntryData& data)
{
   const String& fullName = data.fields[AdbField_FullName];
   const size_t posLast = fullName.rfind('/');
   if ( posLast == String::npos )
      return;

   // Check that this entry was really stored in this way, i.e. that its name
   // is the last component of its full name.
   if ( data.fields[AdbField_NickName] != fullName.substr(posLast + 1) )
      return;

   const String components = fullName.substr(0, posLast);

   String& path = data.path;
   if ( path == components )
   {
      path.clear();
   }
   else if ( path.EndsWith('/' + components) )
   {
      path.erase(path.length() - components.length() - 1);
   }
}

// Migrate all entries of the given group and its subgroups.
bool MigrateGroup(AdbSQLiteStore& store,
                  AdbSQLiteStore::Id book,
                  AdbEntryGroup *group,
                  const String& path,
                  const AdbMigrateOptions& options,
                  AdbMigrateStats& stats,
                  const std::function<void ()>& progress)
{
   wxArrayString names;
   group->GetEntryNames(names);
   for ( const auto& name : names )
   {
      RefCounter<AdbEntry> entry(group->GetEntry(name));
      if ( !entry )
      {
         wxLogWarning(_("Failed to read the address book entry \"%s\"."),
                      path.empty() ? name : path + '/' + name);
         continue;
      }

      AdbEntryData data = AdbGetEntryData(*entry, path);
      if ( AdbMigrateEntry(data, options, stats) )
      {
         if ( data.meta.id.empty() )
            data.meta.id = AdbEntryMetadata::GenerateId();

         if ( !AdbAddOrMergeEntry(store, book, data, stats) )
            return false;
      }

      if ( progress )
         progress();
   }

   names.clear();
   group->GetGroupNames(names);
   for ( const auto& name : names )
   {
      RefCounter<AdbEntryGroup> subgroup(group->GetGroup(name));
      if ( !subgroup )
         continue;

      if ( !MigrateGroup(store,
                         book,
                         subgroup.get(),
                         path.empty() ? name : path + '/' + name,
                         options,
                         stats,
                         progress) )
      {
         return false;
      }
   }

   return true;
}

// Remove the addresses which wouldn't be collected now from the entry.
void RemoveIgnoredAddresses(AdbEntryData& data,
                            const AdbMigrateOptions& options,
                            AdbMigrateStats& stats)
{
   const auto ignore = [&options, &stats](const String& email)
   {
      if ( !options.ignoreAddress(email) )
         return false;

      stats.removedAddresses++;
      return true;
   };

   String& primary = data.fields[AdbField_EMail];
   if ( !primary.empty() && ignore(primary) )
      primary.clear();

   auto& emails = data.emails;
   emails.erase(std::remove_if(emails.begin(), emails.end(), ignore),
                emails.end());

   // Use the first remaining additional address as the primary one if the
   // latter was removed.
   if ( primary.empty() && !emails.empty() )
   {
      primary = emails.front();
      emails.erase(emails.begin());
   }
}

} // anonymous namespace

// ----------------------------------------------------------------------------
// public functions
// ----------------------------------------------------------------------------

AdbEntryData AdbGetEntryData(const AdbEntry& entry, const String& path)
{
   AdbEntryData data;

   for ( size_t n = 0; n < AdbField_Max; n++ )
   {
      switch ( n )
      {
         case AdbField_OtherEMails:
         case AdbField_O_AddrPageLast:
            // These are not real fields.
            break;

         default:
            entry.GetFieldInternal(n, &data.fields[n]);
      }
   }

   const size_t count = entry.GetEMailCount();
   data.emails.reserve(count);
   for ( size_t n = 0; n < count; n++ )
   {
      String email;
      entry.GetEMail(n, &email);
      data.emails.push_back(email);
   }

   data.meta = entry.GetMetadata();
   data.path = path;

   return data;
}

bool AdbMigrateEntry(AdbEntryData& data,
                     const AdbMigrateOptions& options,
                     AdbMigrateStats& stats)
{
   String& comment = data.fields[AdbField_Comments];
   if ( const auto created = ParseAutocollectComment(comment) )
   {
      comment.clear();

      data.meta.autoCollected = true;
      data.meta.created = created;
   }

   RemoveNameComponentsFromPath(data);

   if ( options.autocollectBook )
   {
      if ( !data.path.empty() )
      {
         data.folders.push_back(data.path);
         data.path.clear();
      }

      if ( options.ignoreAddress )
         RemoveIgnoredAddresses(data, options, stats);

      if ( data.fields[AdbField_EMail].empty() )
      {
         stats.skipped++;
         return false;
      }
   }

   return true;
}

bool AdbMergeEntryData(AdbEntryData& data, const AdbEntryData& other)
{
   bool changed = false;

   for ( size_t n = 0; n < AdbField_Max; n++ )
   {
      switch ( n )
      {
         case AdbField_NickName:
            // The name of the entry is never changed.
            continue;

         case AdbField_EMail:
            // Addresses are handled below.
            continue;
      }

      if ( data.fields[n].empty() && !other.fields[n].empty() )
      {
         data.fields[n] = other.fields[n];
         changed = true;
      }
   }

   // Entries may have thousands of addresses, so don't compare each new
   // address with all the existing ones.
   std::unordered_set<String> known;
   const auto addKnown = [&known](const String& email)
   {
      return known.insert(email.Lower()).second;
   };

   addKnown(data.fields[AdbField_EMail]);
   for ( const auto& email : data.emails )
      addKnown(email);

   const auto addEMail = [&data, &changed, &addKnown](const String& email)
   {
      if ( email.empty() || !addKnown(email) )
         return;

      String& primary = data.fields[AdbField_EMail];

      if ( primary.empty() )
         primary = email;
      else
         data.emails.push_back(email);

      changed = true;
   };

   addEMail(other.fields[AdbField_EMail]);
   for ( const auto& email : other.emails )
      addEMail(email);

   for ( const auto& folder : other.folders )
   {
      if ( std::find(data.folders.begin(),
                     data.folders.end(),
                     folder) == data.folders.end() )
      {
         data.folders.push_back(folder);
         changed = true;
      }
   }

   const auto& otherCreated = other.meta.created;
   if ( otherCreated &&
         (!data.meta.created || *otherCreated < *data.meta.created) )
   {
      data.meta.created = otherCreated;
      changed = true;
   }

   // The merged entry is only considered to be autocollected if both of them
   // were, as otherwise it was explicitly created by the user.
   if ( data.meta.autoCollected && !other.meta.autoCollected )
   {
      data.meta.autoCollected = false;
      changed = true;
   }

   return changed;
}

bool AdbAddOrMergeEntry(AdbSQLiteStore& store,
                        AdbSQLiteStore::Id book,
                        const AdbEntryData& data,
                        AdbMigrateStats& stats)
{
   // Entries not used for expansion must not be merged with the ones which
   // are, as this would either hide the addresses of the latter or make the
   // addresses the user didn't want to use for expansion used again.
   const auto isHidden = [](const AdbEntryData& d)
   {
      return d.fields[AdbField_ExpandPriority] == "-1";
   };

   std::optional<AdbSQLiteStore::Id> existing;
   std::optional<AdbEntryData> existingData;

   const String& email = data.fields[AdbField_EMail];
   if ( !email.empty() )
   {
      for ( const auto id : store.FindEntriesByEMail(book, email) )
      {
         existingData = store.LoadEntry(id);
         if ( !existingData )
            return false;

         if ( isHidden(*existingData) == isHidden(data) )
         {
            existing = id;
            break;
         }
      }
   }

   if ( !existing )
   {
      // Entries with the same name in the same group must be merged in any
      // case, as there can be only one of them.
      existing = store.FindEntry(book,
                                 data.path,
                                 data.fields[AdbField_NickName]);
      if ( !existing )
      {
         if ( !store.AddEntry(book, data) )
            return false;

         stats.added++;
         return true;
      }

      existingData = store.LoadEntry(*existing);
      if ( !existingData )
         return false;
   }

   if ( AdbMergeEntryData(*existingData, data) )
   {
      existingData->meta.modified = AdbEntryMetadata::Now();

      if ( !store.UpdateEntry(*existing, *existingData) )
         return false;
   }

   stats.merged++;
   return true;
}

bool AdbMigrateBook(AdbSQLiteStore& store,
                    AdbBook& book,
                    const String& newName,
                    const AdbMigrateOptions& options,
                    AdbMigrateStats& stats,
                    const std::function<void ()>& progress)
{
   AdbSQLiteStore::Transaction transaction(store);

   // Reuse the existing book, which could have been created by a previous
   // migration or before downloading its entries from the server, as the
   // entries are merged.
   auto bookId = store.FindBook(newName);
   if ( !bookId )
   {
      bookId = store.CreateBook(newName);
      if ( !bookId )
         return false;
   }

   // Only copy the title and the description if they are explicitly set
   // and are not the defaults provided by the native provider, and if they
   // are not set in the SQLite book yet, to merge them like the entries.
   const String title = book.GetName();
   if ( title != book.GetFileName() && store.GetBookTitle(*bookId).empty() )
   {
      if ( !store.SetBookTitle(*bookId, title) )
         return false;
   }

   const String desc = book.GetDescription();
   if ( desc != wxFileName(book.GetFileName()).GetName() &&
         store.GetBookDescription(*bookId).empty() )
   {
      if ( !store.SetBookDescription(*bookId, desc) )
         return false;
   }

   if ( !MigrateGroup(store, *bookId, &book, String(), options, stats,
                      progress) )
      return false;

   return transaction.Commit();
}

void AdbMigrateBookList(wxArrayString& books,
                        wxArrayString& providers,
                        const std::function<String (const String&)>&
                           getNewName)
{
   wxArrayString booksNew,
                 providersNew;
   for ( size_t n = 0; n < books.size(); n++ )
   {
      String name = books[n];
      String provider = n < providers.size() ? providers[n] : String();

      if ( provider.empty() || provider == NATIVE_ADB_PROVIDER_NAME )
      {
         const String newName = getNewName(name);
         if ( !newName.empty() )
         {
            name = newName;
            provider = SQLITE_ADB_PROVIDER_NAME;
         }
      }

      // Different old names could correspond to the same book.
      bool duplicate = false;
      for ( size_t m = 0; m < booksNew.size(); m++ )
      {
         if ( booksNew[m] == name && providersNew[m] == provider )
         {
            duplicate = true;
            break;
         }
      }

      if ( !duplicate )
      {
         booksNew.push_back(name);
         providersNew.push_back(provider);
      }
   }

   books = booksNew;
   providers = providersNew;
}
