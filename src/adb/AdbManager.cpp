///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   adb/AdbManager.cpp - implementation of AdbManager class
// Purpose:     AdbManager manages all AdbBooks used by the application
// Author:      Vadim Zeitlin
// Modified by:
// Created:     09.08.98
// CVS-ID:      $Id$
// Copyright:   (c) 1998 Vadim Zeitlin <zeitlin@dptmaths.ens-cachan.fr>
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
#  include "Profile.h"
#  include "MApplication.h"
#  include "guidef.h"
#  include "Moptions.h"		// for MOption
#  include "Mdefaults.h"	// for READ_CONFIG

#  include <wx/log.h>           // for wxLogStatus
#  include <wx/config.h>
#  include <wx/dynarray.h>      // for wxArrayString
#endif // USE_PCH

#include "adb/AdbEntry.h"
#include "adb/AdbFrame.h"        // for GetAdbEditorConfigPath()
#include "adb/AdbBook.h"
#include "adb/AdbManager.h"
#include "adb/AdbDataProvider.h"
#include "adb/AdbDialogs.h"

#include "pointers.h"

// ----------------------------------------------------------------------------
// options we use here
// ----------------------------------------------------------------------------

extern const MOption MP_ADB_SUBSTRINGEXPANSION;

// ----------------------------------------------------------------------------
// types
// ----------------------------------------------------------------------------

// cache: we store pointers to all already created ADBs here (it means that
// once created they're not deleted until the next call to ClearCache)
static ArrayAdbBooks gs_booksCache;

// and the provider (names) for each book
static wxArrayString gs_provCache;

// ----------------------------------------------------------------------------
// private functions
// ----------------------------------------------------------------------------

// helper function: does a recursive search for entries/groups matching the
// given pattern (see AdbManager.h for the possible values of where and how
// paramaters)
static void GroupLookup(
                        ArrayAdbEntries& aEntries,
                        ArrayAdbEntries *aMoreEntries,
                        AdbEntryGroup *pGroup,
                        const String& what,
                        int where,
                        int how,
                        ArrayAdbGroups *aGroups = nullptr,
                        wxSortedArrayString *entriesToIgnore = nullptr
                       );

// search in the books specified or in all loaded books otherwise
//
// return true if anything was found, false otherwise
static bool AdbLookupForEntriesOrGroups(
                                        ArrayAdbEntries& aEntries,
                                        ArrayAdbEntries *aMoreEntries,
                                        const String& what,
                                        int where,
                                        int how,
                                        const ArrayAdbBooks *paBooks,
                                        ArrayAdbGroups *aGroups = nullptr
                                       );

#define CLEAR_ADB_ARRAY(entries)            \
  {                                         \
    size_t nCount = entries.size();         \
    for ( size_t n = 0; n < nCount; n++ ) { \
      entries[n]->DecRef();                 \
    }                                       \
  }

// ============================================================================
// implementation
// ============================================================================

// ----------------------------------------------------------------------------
// lookup index
// ----------------------------------------------------------------------------

// Matches strings against the user-specified pattern in the same way as
// AdbEntryStoredInMemory::Matches() does, but more efficiently.
class AdbPatternMatcher
{
public:
  // "how" is a combination of AdbLookup_XXX flags, but CaseSensitive is not
  // supported: the strings passed to Matches() must be already in lower case
  AdbPatternMatcher(const String& what, int how)
    : m_what(what.Lower())
  {
    if ( how & AdbLookup_Substring )
      m_mode = Mode::Substring;
    else if ( how & AdbLookup_StartsWith )
      m_mode = Mode::StartsWith;
    else
      m_mode = Mode::Exact;

    // only use wildcard matching if really necessary, it's much slower
    if ( m_what.find_first_of("*?") != String::npos ) {
      switch ( m_mode ) {
        case Mode::Substring:
          m_what = '*' + m_what + '*';
          break;

        case Mode::StartsWith:
          m_what += '*';
          break;

        case Mode::Exact:
        case Mode::Wildcard:
          break;
      }

      m_mode = Mode::Wildcard;
    }
  }

  bool Matches(const String& s) const
  {
    switch ( m_mode ) {
      case Mode::Exact:
        return s == m_what;

      case Mode::StartsWith:
        return s.StartsWith(m_what);

      case Mode::Substring:
        return s.find(m_what) != String::npos;

      case Mode::Wildcard:
        return s.Matches(m_what);
    }

    return false;
  }

private:
  enum class Mode { Exact, StartsWith, Substring, Wildcard };

  String m_what;
  Mode m_mode;
};

// Index of all entries and groups of a book allowing to look them up quickly.
//
// Both entries and groups are stored in the order in which GroupLookup()
// visits them, so that searching the index returns the results in the same
// order as searching the book itself would.
class AdbLookupIndex
{
public:
  // used as group index of the entries in the root group, i.e. the book
  static constexpr size_t ROOT_GROUP = static_cast<size_t>(-1);

  struct Group
  {
    size_t parent;          // index of the parent group or ROOT_GROUP
    String name;            // name of the group
    String nameLower;       // and the same name in lower case
  };

  struct Entry
  {
    size_t group;           // index of the containing group or ROOT_GROUP
    String name;            // name of the entry in this group

    // all the fields below are in lower case
    String nickName,
           fullName,
           organization,
           homePage;

    // all e-mail addresses with the main one coming first
    std::vector<String> emails;

    // returns the same value as AdbEntry::Matches() would
    int Matches(const AdbPatternMatcher& matcher, int where) const;
  };

  AdbLookupIndex(AdbBook *book, unsigned long generation)
    : m_generation(generation)
  {
    AddGroup(book, ROOT_GROUP);
  }

  unsigned long GetGeneration() const { return m_generation; }

  const std::vector<Group>& GetGroups() const { return m_groups; }

  // indices of the groups in the order in which they're found by lookup,
  // which is different from the order of GetGroups() which always has
  // parents before their children
  const std::vector<size_t>& GetGroupsLookupOrder() const
    { return m_groupsLookupOrder; }

  const std::vector<Entry>& GetEntries() const { return m_entries; }

  // descriptions of the entries never used for expansion (these entries are
  // not included in GetEntries() at all)
  const wxSortedArrayString& GetEntriesToIgnore() const
    { return m_entriesToIgnore; }

private:
  void AddGroup(AdbEntryGroup *group, size_t groupIndex);

  const unsigned long m_generation;

  std::vector<Group> m_groups;
  std::vector<size_t> m_groupsLookupOrder;
  std::vector<Entry> m_entries;
  wxSortedArrayString m_entriesToIgnore;
};

int
AdbLookupIndex::Entry::Matches(const AdbPatternMatcher& matcher, int where) const
{
  if ( (where & AdbLookup_NickName) && matcher.Matches(nickName) )
    return AdbLookup_NickName;
  if ( (where & AdbLookup_FullName) && matcher.Matches(fullName) )
    return AdbLookup_FullName;
  if ( (where & AdbLookup_Organization) && matcher.Matches(organization) )
    return AdbLookup_Organization;
  if ( (where & AdbLookup_HomePage) && matcher.Matches(homePage) )
    return AdbLookup_HomePage;

  if ( where & AdbLookup_EMail ) {
    for ( const auto& email : emails ) {
      if ( matcher.Matches(email) )
        return AdbLookup_EMail;
    }
  }

  return 0;
}

void AdbLookupIndex::AddGroup(AdbEntryGroup *group, size_t groupIndex)
{
  // subgroups come first, as in GroupLookup()
  wxArrayString names;
  group->GetGroupNames(names);
  for ( const auto& name : names ) {
    RefCounter<AdbEntryGroup> subgroup(group->GetGroup(name));
    if ( !subgroup )
      continue;

    const size_t subgroupIndex = m_groups.size();
    m_groups.push_back({groupIndex, name, name.Lower()});

    AddGroup(subgroup.get(), subgroupIndex);

    m_groupsLookupOrder.push_back(subgroupIndex);
  }

  names.clear();
  group->GetEntryNames(names);
  for ( const auto& name : names ) {
    RefCounter<AdbEntry> entry(group->GetEntry(name));
    if ( !entry )
      continue;

    if ( entry->GetField(AdbField_ExpandPriority) == "-1" ) {
      m_entriesToIgnore.Add(entry->GetDescription());
      continue;
    }

    String s;
    auto getField = [&entry, &s](AdbField field) {
      entry->GetFieldInternal(field, &s);
      return s.Lower();
    };

    Entry e;
    e.group = groupIndex;
    e.name = name;
    e.nickName = getField(AdbField_NickName);
    e.fullName = getField(AdbField_FullName);
    e.organization = getField(AdbField_Organization);
    e.homePage = getField(AdbField_HomePage);

    const size_t count = entry->GetEMailCount();
    e.emails.reserve(count + 1);
    e.emails.push_back(getField(AdbField_EMail));
    for ( size_t n = 0; n < count; n++ ) {
      entry->GetEMail(n, &s);
      e.emails.push_back(s.Lower());
    }

    m_entries.push_back(std::move(e));
  }
}

AdbBook::AdbBook() = default;
AdbBook::~AdbBook() = default;

const AdbLookupIndex *AdbBook::GetLookupIndex()
{
  const unsigned long generation = GetGeneration();
  if ( !generation )
    return nullptr;

  if ( !m_lookupIndex || m_lookupIndex->GetGeneration() != generation ) {
    m_lookupIndex.reset(); // free the memory used by the old one first
    m_lookupIndex = std::make_unique<AdbLookupIndex>(this, generation);
  }

  return m_lookupIndex.get();
}

// Provides the group objects for the groups in the index, creating them only
// when they're needed.
class AdbIndexGroups
{
public:
  AdbIndexGroups(AdbBook *book, const AdbLookupIndex& index)
    : m_book(book), m_index(index), m_groups(index.GetGroups().size())
  {
  }

  // returns nullptr if the group couldn't be created, the returned pointer
  // must not be DecRef()'d
  AdbEntryGroup *Get(size_t n)
  {
    if ( n == AdbLookupIndex::ROOT_GROUP )
      return m_book;

    if ( !m_groups[n] ) {
      const auto& group = m_index.GetGroups()[n];
      if ( AdbEntryGroup *parent = Get(group.parent) )
        m_groups[n].attach(parent->GetGroup(group.name));
    }

    return m_groups[n].get();
  }

private:
  AdbBook * const m_book;
  const AdbLookupIndex& m_index;
  std::vector<RefCounter<AdbEntryGroup>> m_groups;
};

// does the same thing as GroupLookup() but using the index
static void IndexLookup(ArrayAdbEntries& aEntries,
                        ArrayAdbEntries *aMoreEntries,
                        AdbBook *book,
                        const AdbLookupIndex& index,
                        const String& what,
                        int where,
                        int how,
                        ArrayAdbGroups *aGroups,
                        const wxSortedArrayString& entriesToIgnore)
{
  AdbIndexGroups groups(book, index);

  if ( aGroups ) {
    const String nameMatch = what.Lower() + _T('*');

    if ( book->GetName().Lower().Matches(nameMatch) ) {
      book->IncRef();
      aGroups->push_back(book);
    }

    for ( size_t n : index.GetGroupsLookupOrder() ) {
      if ( index.GetGroups()[n].nameLower.Matches(nameMatch) ) {
        if ( AdbEntryGroup *group = groups.Get(n) ) {
          group->IncRef();
          aGroups->push_back(group);
        }
      }
    }
  }

  const AdbPatternMatcher matcher(what, how);
  for ( const auto& e : index.GetEntries() ) {
    const int match = e.Matches(matcher, where);
    if ( !match )
      continue;

    AdbEntryGroup *group = groups.Get(e.group);
    AdbEntry *pEntry = group ? group->GetEntry(e.name) : nullptr;
    if ( !pEntry )
      continue;

    if ( !entriesToIgnore.empty() &&
          entriesToIgnore.Index(pEntry->GetDescription()) != wxNOT_FOUND ) {
      pEntry->DecRef();
      continue;
    }

    // see the comment in GroupLookup()
    if ( match == AdbLookup_NickName || !aMoreEntries )
      aEntries.push_back(pEntry);
    else
      aMoreEntries->push_back(pEntry);
  }
}

// does the same thing as GroupLookup() for the books implementing Lookup()
static void BookLookup(ArrayAdbEntries& aEntries,
                       ArrayAdbEntries *aMoreEntries,
                       AdbBook *book,
                       const String& path,
                       const String& what,
                       int where,
                       int how,
                       ArrayAdbGroups *aGroups,
                       const wxSortedArrayString& entriesToIgnore)
{
  if ( aGroups && path.empty() ) {
    if ( book->GetName().Lower().Matches(what.Lower() + _T('*')) ) {
      book->IncRef();
      aGroups->push_back(book);
    }
  }

  std::vector<AdbLookupResult> results;
  book->Lookup(what, where, how, path, results, aGroups);

  for ( const auto& r : results ) {
    if ( !entriesToIgnore.empty() &&
          entriesToIgnore.Index(r.entry->GetDescription()) != wxNOT_FOUND ) {
      r.entry->DecRef();
      continue;
    }

    // see the comment in GroupLookup()
    if ( r.match == AdbLookup_NickName || !aMoreEntries )
      aEntries.push_back(r.entry);
    else
      aMoreEntries->push_back(r.entry);
  }
}

// ----------------------------------------------------------------------------
// global functions
// ----------------------------------------------------------------------------

// remove (and release) all entries with descriptions in entriesToIgnore
static void RemoveIgnoredEntries(ArrayAdbEntries& entries,
                                 const wxSortedArrayString& entriesToIgnore)
{
  for ( size_t nEntry = entries.size(); nEntry > 0; ) {
    nEntry--;

    if ( entriesToIgnore.Index(entries[nEntry]->GetDescription())
          != wxNOT_FOUND )
    {
      entries[nEntry]->DecRef();
      entries.erase(entries.begin() + nEntry);
    }
  }
}

// recursive (depth first) search
static void GroupLookup(ArrayAdbEntries& aEntries,
                        ArrayAdbEntries *aMoreEntries,
                        AdbEntryGroup *pGroup,
                        const String& what,
                        int where,
                        int how,
                        ArrayAdbGroups *aGroups,
                        wxSortedArrayString *entriesToIgnore)
{
  // check if this book doesn't match itself: the other groups are checked in
  // the parent one but the books don't have a parent
  String nameMatch;
  if ( aGroups ) {
     // we'll use it below
     nameMatch = what.Lower() + _T('*');

     // is it a book?
     if ( !((AdbElement *)pGroup)->GetGroup() ) {
       AdbBook *book = (AdbBook *)pGroup;

       if ( book->GetName().Lower().Matches(nameMatch) ) {
         pGroup->IncRef();

         aGroups->push_back(pGroup);
       }
     }
  }

  wxSortedArrayString entriesToIgnoreLocal;
  if ( !entriesToIgnore )
    entriesToIgnore = &entriesToIgnoreLocal;

  wxArrayString aNames;
  size_t nGroupCount = pGroup->GetGroupNames(aNames);
  for ( size_t nGroup = 0; nGroup < nGroupCount; nGroup++ ) {
    AdbEntryGroup *pSubGroup = pGroup->GetGroup(aNames[nGroup]);

    GroupLookup(aEntries, aMoreEntries, pSubGroup, what, where, how,
                aGroups, entriesToIgnore);

    // groups are matched by name only (case-insensitive)
    if ( aGroups && aNames[nGroup].Lower().Matches(nameMatch) ) {
      aGroups->push_back(pSubGroup);
    }
    else {
      pSubGroup->DecRef();
    }
  }

  bool checkExclusions = false;

  aNames.Empty();
  size_t nEntryCount = pGroup->GetEntryNames(aNames);
  for ( size_t nEntry = 0; nEntry < nEntryCount; nEntry++ ) {
    AdbEntry *pEntry = pGroup->GetEntry(aNames[nEntry]);

    const String desc = pEntry->GetDescription();
    if ( pEntry->GetField(AdbField_ExpandPriority) == _T("-1") )
    {
      // never use this one for expansion and also remember its email so that
      // another entry, with the same email, wouldn't be used neither
      entriesToIgnore->Add(desc);

      // it is still possible that we had other entries with the same address
      // before so set a flag telling us to check whether this was the case at
      // the end
      checkExclusions = true;

      pEntry->DecRef();
      continue;
    }

    if ( entriesToIgnore->Index(desc) != wxNOT_FOUND )
    {
      pEntry->DecRef();
      continue;
    }

    // we put the entries which match with their nick name in one array and
    // the entries which match anywhere else in the other one: see AdbExpand()
    // to see why
    switch ( pEntry->Matches(what, where, how) ) {
      default:                  // matches elsewhere
        if ( aMoreEntries ) {
          aMoreEntries->push_back(pEntry);
          break;
        }
        // else: fall through

      case AdbLookup_NickName:  // match in the entry name
        aEntries.push_back(pEntry);
        break;

      case 0:                   // not found at all
        pEntry->DecRef();
        break;
    }
  }

  if ( checkExclusions ) {
    RemoveIgnoredEntries(aEntries, *entriesToIgnore);
    if ( aMoreEntries )
      RemoveIgnoredEntries(*aMoreEntries, *entriesToIgnore);
  }
}

static bool
AdbLookupForEntriesOrGroups(ArrayAdbEntries& aEntries,
                            ArrayAdbEntries *aMoreEntries,
                            const String& what,
                            int where,
                            int how,
                            const ArrayAdbBooks *paBooks,
                            ArrayAdbGroups *aGroups)
{
  wxASSERT( aEntries.empty() );

  if ( paBooks == nullptr || paBooks->empty() )
    paBooks = &gs_booksCache;

  // the index only supports case-insensitive search
  const bool useIndex = !(how & AdbLookup_CaseSensitive);

  // get the indices first, as we need to exclude the entries ignored in any
  // of the books, even if they come before the book containing the entry
  wxSortedArrayString entriesToIgnore;
  std::vector<const AdbLookupIndex *> indices;
  indices.reserve(paBooks->size());
  for ( AdbBook *book : *paBooks ) {
    const AdbLookupIndex *index = nullptr;
    if ( book->HasLookup() ) {
      book->GetEntriesToIgnore(entriesToIgnore);
    }
    else if ( useIndex ) {
      index = book->GetLookupIndex();
      if ( index ) {
        for ( const auto& desc : index->GetEntriesToIgnore() )
          entriesToIgnore.Add(desc);
      }
    }

    indices.push_back(index);
  }

  size_t nBookCount = paBooks->size();
  for ( size_t nBook = 0; nBook < nBookCount; nBook++ ) {
    AdbBook *book = (*paBooks)[nBook];
    if ( book->HasLookup() ) {
      BookLookup(aEntries, aMoreEntries, book, String(), what, where, how,
                 aGroups, entriesToIgnore);
    }
    else if ( const AdbLookupIndex *index = indices[nBook] ) {
      IndexLookup(aEntries, aMoreEntries, book, *index, what, where, how,
                  aGroups, entriesToIgnore);
    }
    else {
      GroupLookup(aEntries, aMoreEntries,
                  book, what, where, how, aGroups, &entriesToIgnore);
    }
  }

  // return true if something found
  return !aEntries.empty() ||
         (aMoreEntries && !aMoreEntries->empty()) ||
         (aGroups && !aGroups->empty());
}

bool AdbLookup(ArrayAdbEntries& aEntries,
               const String& what,
               int where,
               int how,
               AdbEntryGroup *group)
{
   if ( !group )
      return AdbLookupForEntriesOrGroups(aEntries, nullptr, what, where, how, nullptr);

   // if the group is a book, i.e. has no parent, we can use its index
   if ( !static_cast<AdbElement *>(group)->GetGroup() ) {
      const ArrayAdbBooks books{static_cast<AdbBook *>(group)};
      return AdbLookupForEntriesOrGroups(aEntries, nullptr, what, where, how,
                                         &books);
   }

   // find the book containing this group and the path of the group in it
   String path;
   AdbEntryGroup *top = group;
   for ( ;; ) {
      AdbEntryGroup *parent = static_cast<AdbElement *>(top)->GetGroup();
      if ( !parent )
         break;

      path = path.empty() ? top->GetName() : top->GetName() + '/' + path;
      top = parent;
   }

   AdbBook * const book = static_cast<AdbBook *>(top);
   if ( book->HasLookup() ) {
      wxSortedArrayString entriesToIgnore;
      book->GetEntriesToIgnore(entriesToIgnore);

      BookLookup(aEntries, nullptr, book, path, what, where, how,
                 nullptr, entriesToIgnore);
   }
   else {
      // look just in this group
      GroupLookup(aEntries, nullptr, group, what, where, how);
   }

   return !aEntries.empty();
}

bool
AdbExpand(wxArrayString& results, const String& what, int how, wxFrame *frame)
{
  AdbManager_obj manager;
  CHECK( manager, false, _T("can't expand address: no AdbManager") );

  results.Empty();

  if ( what.empty() )
     return false;

  manager->LoadAll();

  static const int lookupMode = AdbLookup_NickName |
                                AdbLookup_FullName |
                                AdbLookup_EMail;

  // check for a group match too
  ArrayAdbGroups aGroups;
  ArrayAdbEntries aEntries,
                  aMoreEntries;

  // expansion may take a long time ...
  if ( frame )
  {
    wxLogStatus(frame,
                _("Looking for matches for '%s' in the address books..."),
                what);
  }

  MBusyCursor bc;

  if ( AdbLookupForEntriesOrGroups(aEntries, &aMoreEntries, what, lookupMode,
                                   how, nullptr, &aGroups ) ) {
    // first of all, if we had any nick name matches, ignore all the other ones
    // but otherwise use them as well
    if ( aEntries.empty() ) {
      aEntries = aMoreEntries;

      // prevent the dialog below from showing "more matches" button
      aMoreEntries.clear();
    }

    // merge both arrays into one big one: notice that the order is important,
    // the groups should come first (see below)
    ArrayAdbElements aEverything;

    size_t nGroupCount = aGroups.size();
    for ( size_t n = 0; n < nGroupCount; n++ ) {
      aEverything.push_back(aGroups[n]);
    }

    wxArrayString emails;
    wxString email;
    size_t nEntryCount = aEntries.size();
    for ( size_t n = 0; n < nEntryCount; n++ ) {
      AdbEntry *entry = aEntries[n];

      entry->GetField(AdbField_EMail, &email);
      if ( emails.Index(email) == wxNOT_FOUND ) {
        emails.Add(email);
        aEverything.push_back(entry);
      }
      else { // don't propose duplicate entries
        // need to free it here as it won't be freed with all other entries
        // from aEverything below
        entry->DecRef();
      }
    }

    // let the user choose the one he wants
    int rc = AdbShowExpandDialog(aEverything, aMoreEntries, nGroupCount, frame);

    if ( rc != -1 ) {
      size_t index = (size_t)rc;

      if ( index < nGroupCount ) {
        // it's a group, take all entries from it
        AdbEntryGroup *group = aGroups[index];
        wxArrayString aEntryNames;
        size_t count = group->GetEntryNames(aEntryNames);
        for ( size_t n = 0; n < count; n++ ) {
          AdbEntry *entry = group->GetEntry(aEntryNames[n]);
          if ( entry ) {
            results.Add(entry->GetDescription());

            entry->DecRef();
          }
        }

        if ( frame ) {
          wxLogStatus(frame, _("Expanded '%s' using entries from group '%s'"),
                      what, group->GetDescription());
        }
      }
      else {
        // one entry, but in which array?
        size_t count = aEverything.size();
        AdbEntry *entry = index < count ? (AdbEntry *)aEverything[index]
                                        : aMoreEntries[index - count];
        results.Add(entry->GetDescription());

        if ( frame ) {
          String name;
          entry->GetField(AdbField_FullName, &name);
          wxLogStatus(frame, _("Expanded '%s' using entry '%s'"),
                      what, name);
        }
      }
    }
    //else: cancelled by user

    // free all entries and groups
    CLEAR_ADB_ARRAY(aMoreEntries);
    CLEAR_ADB_ARRAY(aEverything);
  }
  else {
    if ( frame )
    {
      wxLogStatus(frame, _("No matches for '%s'."), what);
    }
  }

  return !results.IsEmpty();
}

bool
AdbExpandSingleAddress(String *address,
                       String *subject,
                       Profile *profile,
                       wxFrame *win)
{
   CHECK( address && subject, false, "NULL input address" );

   subject->clear();

   String textOrig = *address;

   // remove "mailto:" prefix if it's there - this is convenient when you paste
   // in an URL from the web browser
   String newText;
   if ( !textOrig.StartsWith(_T("mailto:"), &newText) )
   {
      // if the text already has a '@' inside it and looks like a full email
      // address assume that it doesn't need to be expanded (this saves a lot
      // of time as expanding a non existing address looks through all address
      // books...)
      const size_t posAt = textOrig.find('@');
      if ( posAt != String::npos )
      {
         // also check that the host part of the address is expanded - it
         // should contain at least one dot normally
         if ( textOrig.find('.', posAt + 1) != String::npos )
         {
            // looks like a valid address - nothing to do
            newText = textOrig;
         }
      }

      if ( newText.empty() )
      {
         wxArrayString expansions;

         if ( !AdbExpand(expansions,
                         textOrig,
                         READ_CONFIG(profile, MP_ADB_SUBSTRINGEXPANSION)
                           ? AdbLookup_Substring
                           : AdbLookup_StartsWith,
                         win) )
         {
            // cancelled, indicate it by returning invalid recipient type
            return false;
         }

         // construct the replacement string(s)
         size_t nExpCount = expansions.GetCount();
         for ( size_t nExp = 0; nExp < nExpCount; nExp++ )
         {
            if ( nExp > 0 )
               newText += ", ";

            newText += expansions[nExp];
         }
      }
   }
   else // address following mailto: doesn't need to be expanded
   {
      // this is a non-standard but custom extension: mailto URLs can have
      // extra parameters introduced by '?' and separated by '&'
      const size_t posQuestion  = newText.find('?');
      if ( posQuestion != String::npos )
      {
        size_t posParamStart = posQuestion;
        do
        {
           posParamStart++;
           size_t posEq = newText.find('=', posParamStart);
           if ( posEq != String::npos )
           {
              size_t posParamEnd = newText.find('&', posEq);

              const String param(newText, posParamStart, posEq - posParamStart),
                           value(newText, posEq + 1,
                                 posParamEnd == String::npos
                                   ? posParamEnd
                                   : posParamEnd - posEq - 1);

              if ( wxStricmp(param, _T("subject")) == 0 )
              {
                 *subject = value;
              }
              else
              {
                 // at least cc, bcc and body are also possible but we don't
                 // handle them now
                 wxLogDebug("Ignoring unknown mailto: URL parameter %s=\"%s\"",
                            param, value);
              }

              posParamStart = posParamEnd;
           }
           else // unknown parameter
           {
              wxLogDebug("Ignoring unknown mailto: URL parameter without value");

              posParamStart = newText.find('&', posParamStart);
           }
        }
        while ( posParamStart != String::npos );

        newText.erase(posQuestion, String::npos);
      }
   }

   *address = newText;

   return true;
}

RecipientType
AdbExpandSingleRecipient(String *address,
                         String *subject,
                         Profile *profile,
                         wxFrame *win)
{
   CHECK( address, Recipient_Max, "NULL input address" );

   String text = *address;
   RecipientType rcptType = Recipient_None;
   if ( text.length() > 3 )
   {
      size_t prefixLen = 2; // we only use it if rcptType != Recipient_None

      // check for to:, cc: or bcc: prefix
      if ( text[prefixLen] == ':' )
      {
         if ( toupper(text[0u]) == 'T' && toupper(text[1u]) == 'O' )
            rcptType = Recipient_To;
         else if ( toupper(text[0u]) == 'C' && toupper(text[1u]) == 'C' )
            rcptType = Recipient_Cc;
      }
      else if ( text[++prefixLen] == ':' )
      {
         const String prefix = text(0, 3).Upper();
         if ( prefix == "BCC" )
            rcptType = Recipient_Bcc;
         else if ( prefix == "FCC" )
            rcptType = Recipient_Fcc;
      }

      if ( rcptType != Recipient_None )
      {
         // erase the prefix (length 2 or 3) with the colon
         text.erase(0, prefixLen + 1);
      }
   }

   // folders are not currently expanded (we definitely shouldn't expand them
   // as addresses)
   if ( rcptType != Recipient_Fcc )
   {
      if ( !AdbExpandSingleAddress(&text, subject, profile, win) )
        return Recipient_Max;
   }

   *address = text;

   return rcptType;
}

int
AdbExpandAllRecipients(const String& text,
                       wxArrayString& addresses,
                       wxArrayInt& rcptTypes,
                       String *subject,
                       Profile *profile,
                       wxFrame *win)
{
   addresses.clear();
   rcptTypes.clear();

   int count = 0;
   bool expandedSomething = false; // will be set to true if expand any address

   // expand all addresses, one by one
   const size_t len = text.length();
   String address;
   address.reserve(len);
   bool quoted = false;
   for ( size_t n = 0; n <= len; n++ )
   {
      switch ( const wxChar ch = n == len ? '\0' : (wxChar)text[n] )
      {
         case '"':
            quoted = !quoted;
            // we still need to keep the quotes as otherwise we wouldn't parse
            // the address correctly when creating the mail message later
            address += '"';
            break;

         case '\\':
            // backslash escapes the next character (if there is one), so
            // append it without special handling, even if it's a quote or
            // address separator
            if ( n < len - 1 )
               address += text[++n];
            else
               wxLogWarning(_("Trailing backslash ignored."));
            break;

         case ' ':
            // skip leading spaces unless they're quoted (note that we don't
            // ignore trailing spaces because we want "Dan " to expand into
            // "Dan Black" but not into "Danish guy")
            if ( quoted || !address.empty() )
               address += ch;
            break;

         case '\0':
            if ( quoted )
            {
               wxLogWarning(_("Closing open quote implicitly."));
               quoted = false;
            }
            // fall through

         case ',':
         case ';':
            if ( !quoted )
            {
               // end of this address component, expand and remember it
               RecipientType rcptType =
                 AdbExpandSingleRecipient(&address, subject, profile, win);
               if ( rcptType != Recipient_Max )
               {
                  expandedSomething = true;
               }
               else // expansion of this address failed
               {
                  // still continue with the other ones but don't set
                  // expandedSomething so that our caller will know if we
                  // didn't do anything at all
                  rcptType = Recipient_None;
               }

               addresses.push_back(address);
               rcptTypes.push_back(rcptType);
               count++;
               address.clear();
               break;
            }
            //else: quoted address separators are not special, fall through

         default:
            // just accumulate in the current address
            address += ch;
      }
   }

   return expandedSomething ? count : -1;
}

// ----------------------------------------------------------------------------
// AdbManager static functions and variables
// ----------------------------------------------------------------------------

AdbManager *AdbManager::ms_pManager = nullptr;

// create the manager object if it doesn't exist yet and return it
AdbManager *AdbManager::Get()
{
  if ( ms_pManager ==  nullptr ) {
    // create it
    ms_pManager = new AdbManager;

    // artificially bump up the ref count so it will be never deleted (if the
    // calling code behaves properly) until the very end of the application
    ms_pManager->IncRef();

    wxLogTrace(_T("adb"), _T("AdbManager created."));
  }
  else {
    // just inc ref count on the existing one
    ms_pManager->IncRef();
  }

  wxASSERT( ms_pManager != nullptr );

  return ms_pManager;
}

// decrement the ref count of the manager object
void AdbManager::Unget()
{
  wxCHECK_RET( ms_pManager,
               _T("AdbManager::Unget() called without matching Get()!") );

  if ( !ms_pManager->DecRef() ) {
    // the object deleted itself
    ms_pManager = nullptr;

    wxLogTrace(_T("adb"), _T("AdbManager deleted."));
  }
}

// force the deletion of ms_pManager
void AdbManager::Delete()
{
  // we should only be called when the program terminates, otherwise some
  // objects could still have references to us
  ASSERT_MSG( !mApplication->IsRunning(),
              _T("AdbManager::Delete() called, but the app is still running!") );

#ifdef DEBUG
  size_t count = 0;
#endif

  while ( ms_pManager ) {
    #ifdef DEBUG
      count++;
    #endif

    Unget();
  }

  // there should be _exactly_ one extra IncRef(), not several
  ASSERT_MSG( count < 2, _T("Forgot AdbManager::Unget() somewhere") );
}

// ----------------------------------------------------------------------------
// AdbManager public methods
// ----------------------------------------------------------------------------

// create a new address book using specified provider or trying all of them
// if it's NULL
AdbBook *AdbManager::CreateBook(const String& name,
                                AdbDataProvider *provider,
                                String *providerName)
{
   AdbBook *book = nullptr;

   // first see if we don't already have it
   book = FindInCache(name, provider);
   if ( book )
   {
      book->IncRef();
      return book;
   }

   // no, must create a new one
   AdbDataProvider *prov = nullptr;
   if ( provider )
   {
      prov = provider;
      prov->IncRef();
   }
   if ( prov == nullptr )
      prov = AutodetectFormat(name);
   if ( prov == nullptr )
      prov = CreateNative(name);
   if ( prov == nullptr )
      prov = MatchBookName(name);

   if ( providerName && prov )
   {
      // return the provider name if asked for it
      *providerName = prov->GetProviderName();
   }
   
   if ( prov ) {
      book = prov->CreateBook(name);
   }

   if ( book == nullptr ) {
      wxLogError(_("Can't open the address book '%s'."), name);
   }
   else {
      book->IncRef();
      gs_booksCache.push_back(book);
      gs_provCache.Add(prov->GetProviderName());
   }

   if ( prov )
      prov->DecRef();

   return book;
}

/*static*/ AdbDataProvider *AdbManager::AutodetectFormat(const String& name)
{
   for ( AdbDataProvider::AdbProviderInfo *info
      = AdbDataProvider::ms_listProviders; info; info = info->pNext )
   {
      AdbDataProvider *prov = info->CreateProvider();
      
      if ( prov->TestBookAccess(name,
         AdbDataProvider::Test_AutodetectCapable)
         && prov->TestBookAccess(name, AdbDataProvider::Test_OpenReadOnly) )
      {
         return prov;
      }

      prov->DecRef();
   }
   
   return nullptr;
}

/*static*/ AdbDataProvider *AdbManager::CreateNative(const String& name)
{
   AdbDataProvider *prov = AdbDataProvider::GetNativeProvider();
   
   if ( prov->TestBookAccess(name, AdbDataProvider::Test_Create) )
      return prov;
      
   prov->DecRef();
   return nullptr;
}

/*static*/ AdbDataProvider *AdbManager::MatchBookName(const String& name)
{
   for ( AdbDataProvider::AdbProviderInfo *info
      = AdbDataProvider::ms_listProviders; info; info = info->pNext )
   {
      AdbDataProvider *prov = info->CreateProvider();
      
      if ( prov->TestBookAccess(name, AdbDataProvider::Test_RecognizesName)
         && prov->TestBookAccess(name, AdbDataProvider::Test_Create) )
         return prov;

      prov->DecRef();
   }
   
   return nullptr;
}

size_t AdbManager::GetBookCount() const
{
  ASSERT_MSG( gs_provCache.Count() == gs_booksCache.size(),
              _T("mismatch between gs_booksCache and gs_provCache!") );

  return gs_booksCache.size();
}

AdbBook *AdbManager::GetBook(size_t n) const
{
  AdbBook *book = gs_booksCache[n];
  book->IncRef();

  return book;
}

// FIXME it shouldn't even know about AdbEditor existence! but this would
// involve changing AdbFrame.cpp to use this function somehow and I don't have
// the time to do it right now...
void AdbManager::LoadAll()
{
  wxConfigBase *conf = mApplication->GetProfile()->GetConfig();
  conf->SetPath(GetAdbEditorConfigPath());

  wxArrayString astrAdb, astrProv;
  RestoreArray(conf, astrAdb, _T("AddressBooks"));
  RestoreArray(conf, astrProv, _T("Providers"));

  wxString strProv;
  AdbDataProvider *pProvider;
  size_t nCount = astrAdb.Count();
  for ( size_t n = 0; n < nCount; n++ ) {
    if ( n < astrProv.Count() )
      strProv = astrProv[n];
    else
      strProv.Empty();

    if ( strProv.empty() ) {
      pProvider = nullptr;
    }
    else {
      pProvider = AdbDataProvider::GetProviderByName(strProv);

      // the provider used for this book doesn't exist any more, don't try to
      // open it using another one (the message about this is given by the ADB
      // editor, which also removes such books from the list)
      if ( !pProvider )
        continue;
    }

    // it's getting worse and worse... we're using our knowledge of internal
    // structure of AdbManager here: we know the book will not be deleted
    // after this DecRef because the cache also has a lock on it
    SafeDecRef(CreateBook(astrAdb[n], pProvider));

    SafeDecRef(pProvider);
  }
}

void AdbManager::ClearCache()
{
  size_t nCount = gs_booksCache.size();
  for ( size_t n = 0; n < nCount; n++ ) {
    gs_booksCache[n]->DecRef();
  }

  gs_booksCache.clear();

  gs_provCache.Clear();
}

AdbManager::~AdbManager()
{
  ClearCache();
}

// ----------------------------------------------------------------------------
// AdbManager private methods
// ----------------------------------------------------------------------------

AdbBook *AdbManager::FindInCache(const String& name,
                                 const AdbDataProvider *provider) const
{
  AdbBook *book;
  size_t nCount = gs_booksCache.size();
  for ( size_t n = 0; n < nCount; n++ ) {
    if ( provider && provider->GetProviderName() != gs_provCache[n] ) {
      // don't compare books belonging to different providers
      continue;
    }

    book = gs_booksCache[n];
    if ( book->IsSameAs(name) )
      return book;
  }

  return nullptr;
}

// ----------------------------------------------------------------------------
// AdbManager debugging support
// ----------------------------------------------------------------------------

#ifdef DEBUG

String AdbManager::DebugDump() const
{
  String str = MObjectRC::DebugDump();
  str << (int)gs_booksCache.size() << _T("books in cache");

  return str;
}

#endif // DEBUG

/* vi: set ts=2 sw=2: */
