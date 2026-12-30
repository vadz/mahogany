///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   adb/ProvSQLite.cpp
// Purpose:     AdbDataProvider storing address books in SQLite database
// Author:      Vadim Zeitlin
// Created:     2026-12-15
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

/*
   This provider stores all address books in a single SQLite database, see
   AdbSQLiteStore and doc/adb-sync.md for more details.

   Book "names" used by AdbManager and saved in the configuration are the
   names of the books in the database, which never change, while the name
   shown to the user and returned by AdbBook::GetName() can be changed.

   Groups only exist as paths of the entries in them, so a group without
   entries doesn't exist in the database. The groups created during this
   session are remembered in memory, so that it is possible to create a group
   and then add entries to it, but they disappear if no entries are added to
   them.
 */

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

#  include <wx/log.h>
#endif // USE_PCH

#include <wx/filefn.h>

#include "adb/AdbBook.h"
#include "adb/AdbDataProvider.h"
#include "adb/AdbEntry.h"
#include "adb/AdbSQLiteStore.h"
#include "adb/ProvSQLite.h"

#include "pointers.h"

#include <algorithm>
#include <map>
#include <set>

// ----------------------------------------------------------------------------
// constants
// ----------------------------------------------------------------------------

namespace
{

// Name of the database file in the user directory.
const char* const ADB_DATABASE_NAME = "addressbook.db";

// Return the path of the child with the given name of the group with the
// given path.
String GetChildPath(const String& path, const String& name)
{
   return path.empty() ? name : path + '/' + name;
}

// Return the store used by all the books, opening it if necessary.
//
// If create is false and the database doesn't exist yet, returns nullptr.
std::shared_ptr<AdbSQLiteStore> GetDefaultStore(bool create)
{
   // Don't keep the database open when it's not used any more.
   static std::weak_ptr<AdbSQLiteStore> s_store;

   auto store = s_store.lock();
   if ( !store )
   {
      String path = mApplication->GetLocalDir();
      path << DIR_SEPARATOR << ADB_DATABASE_NAME;

      if ( !create && !wxFileExists(path) )
         return nullptr;

      store = AdbSQLiteStore::Open(path);
      s_store = store;
   }

   return store;
}

} // anonymous namespace

// ----------------------------------------------------------------------------
// private classes
// ----------------------------------------------------------------------------

class SQLiteBook;

// Common implementation of AdbEntryGroup functions for the books and groups.
template <class Base>
class SQLiteGroupBase : public Base
{
public:
   size_t GetEntryNames(wxArrayString& aNames) const override;
   size_t GetGroupNames(wxArrayString& aNames) const override;

   AdbEntry *GetEntry(const String& name) override;
   AdbEntryGroup *GetGroup(const String& name) const override;

   bool Exists(const String& path) override;

   AdbEntry *CreateEntry(const String& name) override;
   AdbEntryGroup *CreateGroup(const String& name) override;

   void DeleteEntry(const String& name) override;
   void DeleteGroup(const String& name) override;

   AdbEntry *FindEntry(const wxChar * /* szName */) override
      { return nullptr; }

   using Base::GetGroup;

   // Get the full path of this group, empty for the book itself.
   const String& GetPath() const { return m_path; }

protected:
   explicit SQLiteGroupBase(const String& path) : m_path(path) { }

   // Return the book containing this group.
   virtual SQLiteBook& GetBook() const = 0;

private:
   const String m_path;
};

// AdbEntry implementation keeping all data in memory and saving it to the
// database if it was modified.
class SQLiteEntry : public AdbEntryStoredInMemory
{
public:
   // The entry takes a reference to the group.
   SQLiteEntry(AdbEntryGroup *group,
               SQLiteBook& book,
               AdbSQLiteStore::Id id,
               const AdbEntryData& data);

   AdbEntryGroup *GetGroup() const override { return m_group; }

   AdbEntryMetadata GetMetadata() const override { return m_meta; }
   void SetMetadata(const AdbEntryMetadata& meta) override;

   void AddFolder(const String& folder) override;

   MOBJECT_DEBUG(SQLiteEntry)

private:
   virtual ~SQLiteEntry();

   // Save the entry data in the database.
   bool Save();

   AdbEntryGroup * const m_group;
   SQLiteBook& m_book;
   const AdbSQLiteStore::Id m_id;

   // The data not handled by the base class.
   AdbEntryMetadata m_meta;
   String m_path;
   std::vector<String> m_folders;

   // Set if SetMetadata() was called.
   bool m_metaChanged = false;

   GCC_DTOR_WARN_OFF
};

// A group in a book.
class SQLiteEntryGroup : public SQLiteGroupBase<AdbEntryGroupCommon>
{
public:
   // The group takes a reference to its parent.
   SQLiteEntryGroup(AdbEntryGroup *parent,
                    SQLiteBook& book,
                    const String& name,
                    const String& path)
      : SQLiteGroupBase(path),
        m_parent(parent),
        m_book(book),
        m_name(name)
   {
      m_parent->IncRef();
   }

   AdbEntryGroup *GetGroup() const override { return m_parent; }
   String GetName() const override { return m_name; }

   using SQLiteGroupBase::GetGroup;

   MOBJECT_DEBUG(SQLiteEntryGroup)

protected:
   SQLiteBook& GetBook() const override { return m_book; }

private:
   virtual ~SQLiteEntryGroup() { m_parent->DecRef(); }

   AdbEntryGroup * const m_parent;
   SQLiteBook& m_book;
   const String m_name;

   GCC_DTOR_WARN_OFF
};

// A book stored in the database.
class SQLiteBook : public SQLiteGroupBase<AdbBook>
{
public:
   SQLiteBook(const std::shared_ptr<AdbSQLiteStore>& store,
              AdbSQLiteStore::Id id,
              const String& name)
      : SQLiteGroupBase(String()),
        m_store(store),
        m_id(id),
        m_name(name)
   {
   }

   AdbSQLiteStore& GetStore() const { return *m_store; }
   AdbSQLiteStore::Id GetId() const { return m_id; }

   // Functions for working with the groups existing only in memory.
   void AddEmptyGroup(const String& path);
   void RemoveEmptyGroups(const String& path);
   bool HasEmptyGroup(const String& path) const;
   // Append the names of the empty subgroups of the given group which are
   // not in the names yet, return true if anything was added.
   bool GetEmptyGroupNames(const String& path,
                           std::vector<String>& names) const;

   // AdbElement
   AdbEntryGroup *GetGroup() const override { return nullptr; }

   using SQLiteGroupBase::GetGroup;

   // AdbBook
   bool IsSameAs(const String& name) const override
      { return m_name.IsSameAs(name, false); }
   String GetFileName() const override { return m_name; }

   void SetName(const String& name) override;
   String GetName() const override;

   void SetDescription(const String& desc) override;
   String GetDescription() const override;

   size_t GetNumberOfEntries() const override;

   bool IsLocal() const override { return true; }
   bool SupportsFolders() const override { return true; }
   bool IsReadOnly() const override { return false; }

   bool HasLookup() const override { return true; }
   void Lookup(const String& what,
               int where,
               int how,
               const String& path,
               std::vector<AdbLookupResult>& results,
               std::vector<AdbEntryGroup *> *groups) override;
   void GetEntriesToIgnore(wxSortedArrayString& descs) override;

   MOBJECT_DEBUG(SQLiteBook)

protected:
   SQLiteBook& GetBook() const override
      { return const_cast<SQLiteBook&>(*this); }

private:
   virtual ~SQLiteBook() = default;

   const std::shared_ptr<AdbSQLiteStore> m_store;
   const AdbSQLiteStore::Id m_id;
   const String m_name;

   // Paths of the groups created during this session, which may be empty.
   std::set<String> m_emptyGroups;

   GCC_DTOR_WARN_OFF
};

// Helper creating group objects for the given paths in the book, reusing
// them for the same paths.
class SQLiteGroupsCache
{
public:
   explicit SQLiteGroupsCache(SQLiteBook& book) : m_book(book) { }

   // Return the group with the given path, the returned pointer must not be
   // DecRef()'d.
   AdbEntryGroup *Get(const String& path);

private:
   SQLiteBook& m_book;

   std::map<String, RefCounter<AdbEntryGroup>> m_groups;
};

// Our AdbDataProvider implementation.
class SQLiteDataProvider : public AdbDataProvider
{
public:
   AdbBook *CreateBook(const String& name) override;
   bool EnumBooks(wxArrayString& aNames) override;
   bool DeleteBook(AdbBook *book) override;
   bool TestBookAccess(const String& name, AdbTests test) override;

   bool HasField(AdbField /* field */) const override { return true; }
   bool HasMultipleEMails() const override { return true; }

   MOBJECT_DEBUG(SQLiteDataProvider)

   DECLARE_ADB_PROVIDER(SQLiteDataProvider);
};

IMPLEMENT_ADB_PROVIDER(SQLiteDataProvider, true, "Local database",
                       Name_String);

// ============================================================================
// implementation
// ============================================================================

// ----------------------------------------------------------------------------
// SQLiteGroupBase
// ----------------------------------------------------------------------------

template <class Base>
size_t SQLiteGroupBase<Base>::GetEntryNames(wxArrayString& aNames) const
{
   SQLiteBook& book = GetBook();

   const auto names = book.GetStore().GetEntryNames(book.GetId(), m_path);

   aNames.clear();
   for ( const auto& name : names )
      aNames.push_back(name);

   return aNames.size();
}

template <class Base>
size_t SQLiteGroupBase<Base>::GetGroupNames(wxArrayString& aNames) const
{
   SQLiteBook& book = GetBook();

   auto names = book.GetStore().GetGroupNames(book.GetId(), m_path);
   if ( book.GetEmptyGroupNames(m_path, names) )
      AdbSQLiteStore::SortNames(names);

   aNames.clear();
   for ( const auto& name : names )
      aNames.push_back(name);

   return aNames.size();
}

template <class Base>
AdbEntry *SQLiteGroupBase<Base>::GetEntry(const String& name)
{
   SQLiteBook& book = GetBook();
   AdbSQLiteStore& store = book.GetStore();

   const auto id = store.FindEntry(book.GetId(), m_path, name);
   if ( !id )
      return nullptr;

   const auto data = store.LoadEntry(*id);
   if ( !data )
      return nullptr;

   return new SQLiteEntry(this, book, *id, *data);
}

template <class Base>
AdbEntryGroup *SQLiteGroupBase<Base>::GetGroup(const String& name) const
{
   SQLiteBook& book = GetBook();

   // The cast is safe because we don't really modify this object, we just
   // need a non-const pointer to IncRef() it.
   return new SQLiteEntryGroup(const_cast<SQLiteGroupBase *>(this),
                               book,
                               name,
                               GetChildPath(m_path, name));
}

template <class Base>
bool SQLiteGroupBase<Base>::Exists(const String& name)
{
   SQLiteBook& book = GetBook();
   AdbSQLiteStore& store = book.GetStore();

   if ( store.FindEntry(book.GetId(), m_path, name) )
      return true;

   const String path = GetChildPath(m_path, name);

   return book.HasEmptyGroup(path) || store.GroupExists(book.GetId(), path);
}

template <class Base>
AdbEntry *SQLiteGroupBase<Base>::CreateEntry(const String& name)
{
   CHECK( !name.empty(), nullptr, "can't create entries with empty names" );

   SQLiteBook& book = GetBook();
   AdbSQLiteStore& store = book.GetStore();

   if ( store.FindEntry(book.GetId(), m_path, name) )
   {
      wxLogError(_("Entry \"%s\" already exists in the address book \"%s\"."),
                 name, book.GetName());
      return nullptr;
   }

   AdbEntryData data;
   data.fields[AdbField_NickName] = name;
   data.meta = AdbEntryMetadata::ForNewEntry();
   data.path = m_path;

   const auto id = store.AddEntry(book.GetId(), data);
   if ( !id )
      return nullptr;

   return new SQLiteEntry(this, book, *id, data);
}

template <class Base>
AdbEntryGroup *SQLiteGroupBase<Base>::CreateGroup(const String& name)
{
   CHECK( !name.empty(), nullptr, "can't create groups with empty names" );

   SQLiteBook& book = GetBook();

   const String path = GetChildPath(m_path, name);
   if ( !book.GetStore().GroupExists(book.GetId(), path) )
      book.AddEmptyGroup(path);

   return new SQLiteEntryGroup(this, book, name, path);
}

template <class Base>
void SQLiteGroupBase<Base>::DeleteEntry(const String& name)
{
   SQLiteBook& book = GetBook();
   AdbSQLiteStore& store = book.GetStore();

   if ( const auto id = store.FindEntry(book.GetId(), m_path, name) )
      store.DeleteEntry(*id);
}

template <class Base>
void SQLiteGroupBase<Base>::DeleteGroup(const String& name)
{
   SQLiteBook& book = GetBook();

   const String path = GetChildPath(m_path, name);

   book.RemoveEmptyGroups(path);
   book.GetStore().DeleteGroup(book.GetId(), path);
}

// ----------------------------------------------------------------------------
// SQLiteEntry
// ----------------------------------------------------------------------------

SQLiteEntry::SQLiteEntry(AdbEntryGroup *group,
                         SQLiteBook& book,
                         AdbSQLiteStore::Id id,
                         const AdbEntryData& data)
           : m_group(group),
             m_book(book),
             m_id(id),
             m_meta(data.meta),
             m_path(data.path),
             m_folders(data.folders)
{
   m_group->IncRef();

   m_astrFields.reserve(AdbField_Max);
   for ( const auto& field : data.fields )
      m_astrFields.push_back(field);

   for ( const auto& email : data.emails )
      m_astrEmails.push_back(email);
}

SQLiteEntry::~SQLiteEntry()
{
   if ( m_bDirty )
      Save();

   m_group->DecRef();
}

void SQLiteEntry::SetMetadata(const AdbEntryMetadata& meta)
{
   m_meta = meta;
   m_metaChanged = true;
   m_bDirty = true;
}

void SQLiteEntry::AddFolder(const String& folder)
{
   if ( std::find(m_folders.begin(),
                  m_folders.end(),
                  folder) != m_folders.end() )
   {
      return;
   }

   m_folders.push_back(folder);
   m_bDirty = true;
}

bool SQLiteEntry::Save()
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
            GetFieldInternal(n, &data.fields[n]);
      }
   }

   for ( const auto& email : m_astrEmails )
      data.emails.push_back(email);

   if ( !m_metaChanged )
      m_meta.modified = AdbEntryMetadata::Now();

   data.meta = m_meta;
   data.path = m_path;
   data.folders = m_folders;

   if ( !m_book.GetStore().UpdateEntry(m_id, data) )
      return false;

   m_bDirty = false;

   return true;
}

// ----------------------------------------------------------------------------
// SQLiteBook
// ----------------------------------------------------------------------------

void SQLiteBook::AddEmptyGroup(const String& path)
{
   m_emptyGroups.insert(path);
}

void SQLiteBook::RemoveEmptyGroups(const String& path)
{
   const String prefix = path + '/';
   for ( auto it = m_emptyGroups.begin(); it != m_emptyGroups.end(); )
   {
      if ( *it == path || it->StartsWith(prefix) )
      {
         it = m_emptyGroups.erase(it);
      }
      else
      {
         ++it;
      }
   }
}

bool SQLiteBook::HasEmptyGroup(const String& path) const
{
   // The group also exists if any of its subgroups does.
   const String prefix = path + '/';
   for ( const auto& p : m_emptyGroups )
   {
      if ( p == path || p.StartsWith(prefix) )
         return true;
   }

   return false;
}

bool
SQLiteBook::GetEmptyGroupNames(const String& path,
                               std::vector<String>& names) const
{
   bool added = false;

   const String prefix = path.empty() ? String() : path + '/';
   for ( const auto& p : m_emptyGroups )
   {
      String rest;
      if ( !p.StartsWith(prefix, &rest) )
         continue;

      const String name = rest.BeforeFirst('/');
      if ( std::find(names.begin(), names.end(), name) == names.end() )
      {
         names.push_back(name);
         added = true;
      }
   }

   return added;
}

void SQLiteBook::SetName(const String& name)
{
   m_store->SetBookTitle(m_id, name);
}

String SQLiteBook::GetName() const
{
   const String title = m_store->GetBookTitle(m_id);

   return title.empty() ? m_name : title;
}

void SQLiteBook::SetDescription(const String& desc)
{
   m_store->SetBookDescription(m_id, desc);
}

String SQLiteBook::GetDescription() const
{
   return m_store->GetBookDescription(m_id);
}

size_t SQLiteBook::GetNumberOfEntries() const
{
   return m_store->GetEntryCount(m_id);
}

void SQLiteBook::Lookup(const String& what,
                        int where,
                        int how,
                        const String& path,
                        std::vector<AdbLookupResult>& results,
                        std::vector<AdbEntryGroup *> *groups)
{
   SQLiteGroupsCache groupsCache(*this);

   for ( const auto& m : m_store->Lookup(m_id, path, what, where, how) )
   {
      const auto data = m_store->LoadEntry(m.id);
      if ( !data )
         continue;

      results.push_back({new SQLiteEntry(groupsCache.Get(m.path),
                                         *this,
                                         m.id,
                                         *data),
                         m.match});
   }

   if ( !groups )
      return;

   // Add the groups existing only in memory, and all their parents, to the
   // groups existing in the database.
   std::set<String> allPaths;
   for ( const auto& p : m_store->GetAllGroupPaths(m_id) )
      allPaths.insert(p);

   for ( String p : m_emptyGroups )
   {
      while ( allPaths.insert(p).second )
      {
         const size_t pos = p.rfind('/');
         if ( pos == String::npos )
            break;

         p.erase(pos);
      }
   }

   std::vector<String> paths(allPaths.begin(), allPaths.end());
   AdbSQLiteStore::SortPathsForLookup(paths);

   const String prefix = path.empty() ? String() : path + '/';
   const String nameMatch = what.Lower() + '*';
   for ( const auto& p : paths )
   {
      if ( !p.StartsWith(prefix) )
         continue;

      if ( !p.AfterLast('/').Lower().Matches(nameMatch) )
         continue;

      AdbEntryGroup * const group = groupsCache.Get(p);
      group->IncRef();
      groups->push_back(group);
   }
}

void SQLiteBook::GetEntriesToIgnore(wxSortedArrayString& descs)
{
   SQLiteGroupsCache groupsCache(*this);

   const auto ids = m_store->FindHiddenEntries(m_id);
   for ( const auto id : ids )
   {
      const auto data = m_store->LoadEntry(id);
      if ( !data )
         continue;

      RefCounter<AdbEntry> entry(new SQLiteEntry(groupsCache.Get(data->path),
                                                 *this,
                                                 id,
                                                 *data));
      descs.Add(entry->GetDescription());
   }
}

// ----------------------------------------------------------------------------
// SQLiteGroupsCache
// ----------------------------------------------------------------------------

AdbEntryGroup *SQLiteGroupsCache::Get(const String& path)
{
   if ( path.empty() )
      return &m_book;

   // Notice that the reference remains valid even if the recursive call
   // below inserts more elements into the map.
   auto& group = m_groups[path];
   if ( !group )
   {
      const size_t pos = path.rfind('/');

      AdbEntryGroup * const
         parent = Get(pos == String::npos ? String() : path.substr(0, pos));

      const String name = pos == String::npos ? path : path.substr(pos + 1);

      group.attach(new SQLiteEntryGroup(parent, m_book, name, path));
   }

   return group.get();
}

// ----------------------------------------------------------------------------
// SQLiteDataProvider
// ----------------------------------------------------------------------------

AdbBook *SQLiteDataProvider::CreateBook(const String& name)
{
   if ( !TestBookAccess(name, Test_Create) )
   {
      wxLogError(_("Invalid address book name \"%s\": it must be non-empty "
                   "and can't contain slashes."), name);
      return nullptr;
   }

   const auto store = GetDefaultStore(true);
   if ( !store )
      return nullptr;

   auto id = store->FindBook(name);
   if ( !id )
   {
      id = store->CreateBook(name);
      if ( !id )
         return nullptr;
   }

   // Use the name as stored in the database, which may differ in case from
   // the one we were given.
   return new SQLiteBook(store, *id, store->GetBookName(*id));
}

bool SQLiteDataProvider::EnumBooks(wxArrayString& aNames)
{
   const auto store = GetDefaultStore(false);
   if ( !store )
      return true;

   for ( const auto& name : store->GetBookNames() )
      aNames.push_back(name);

   return true;
}

bool SQLiteDataProvider::DeleteBook(AdbBook *book)
{
   const auto sqliteBook = dynamic_cast<SQLiteBook *>(book);
   CHECK( sqliteBook, false, "not a SQLite address book" );

   return sqliteBook->GetStore().DeleteBook(sqliteBook->GetId());
}

bool SQLiteDataProvider::TestBookAccess(const String& name, AdbTests test)
{
   switch ( test )
   {
      case Test_Open:
      case Test_OpenReadOnly:
         {
            // Don't create the database just to check if the book exists.
            const auto store = GetDefaultStore(false);
            return store && store->FindBook(name);
         }

      case Test_Create:
         // The names are used as IMAP folder names when synchronizing, so
         // don't allow them to contain the hierarchy separator.
         return !name.empty() && name.find('/') == String::npos;

      case Test_AutodetectCapable:
         return true;

      case Test_RecognizesName:
         return false;
   }

   FAIL_MSG( "invalid test in TestBookAccess" );

   return false;
}

// ----------------------------------------------------------------------------
// debugging support
// ----------------------------------------------------------------------------

#ifdef DEBUG

String SQLiteEntry::DebugDump() const
{
   String str = MObjectRC::DebugDump();
   str << "id = " << m_id << ", name = '" << m_astrFields[0] << '\'';

   return str;
}

String SQLiteEntryGroup::DebugDump() const
{
   String str = MObjectRC::DebugDump();
   str << "path = '" << GetPath() << '\'';

   return str;
}

String SQLiteBook::DebugDump() const
{
   String str = MObjectRC::DebugDump();
   str << "name = '" << m_name << '\'';

   return str;
}

String SQLiteDataProvider::DebugDump() const
{
   return MObjectRC::DebugDump();
}

#endif // DEBUG

// ----------------------------------------------------------------------------
// public functions
// ----------------------------------------------------------------------------

std::shared_ptr<AdbSQLiteStore> GetSQLiteAdbStore()
{
   return GetDefaultStore(true);
}

std::shared_ptr<AdbSQLiteStore> GetExistingSQLiteAdbStore()
{
   return GetDefaultStore(false);
}
