// //// //// //// //// //// //// //// //// //// //// //// //// //// //// //////
// Project:     M - cross platform e-mail GUI client
// File name:   adb/AdbBook.h - address book public interface
// Purpose:     AdbBook defines an abstract interface for any ADB (sic!)
// Author:      Vadim Zeitlin
// Modified by:
// Created:     09.08.98
// CVS-ID:      $Id$
// Copyright:   (c) 1998 Vadim Zeitlin <zeitlin@dptmaths.ens-cachan.fr>
// Licence:     M license
// //// //// //// //// //// //// //// //// //// //// //// //// //// //// //////

#ifndef   _ADBBOOK_H
#define   _ADBBOOK_H

#include "adb/AdbEntry.h"    // the base class declaration

#include <memory>
#include <vector>

class AdbLookupIndex;
class wxSortedArrayString;

// entry found by AdbBook::Lookup()
struct AdbLookupResult
{
  // the entry, it must be DecRef()'d by the caller
  AdbEntry *entry = nullptr;

  // AdbLookup_XXX field constant indicating where did the entry match
  int match = 0;
};

/**
  An address book contains entries and groups of entries. There are two sorts
  of address book: local and others. We assume that the entries of the local
  books can be enumerated quickly and that there are relatively few of them, so
  we show the local address books in the wxAdbEditFrame. The others (non local)
  might represent, for example, global Internet directory services.

  AdbBook is an interface class which doesn't provide any mean to create the
  books: this is done with AdbManager which in turn uses (one of)
  AdbDataProviders to actually create the book.

  This class derives from MObjectRC and uses reference counting, see
  the comments in MObject.h for more details about it.
*/

class AdbBook : public AdbEntryGroupCommon
{
public:
  // accessors
    // compare this book with the book named 'name' and return TRUE if it's the
    // same (dumb name comparaison doesn't work for file based books)
  virtual bool IsSameAs(const String& name) const = 0;
    // get the "file name" (which uniquely identifies the book), return an
    // empty string for the non file based books
  virtual String GetFileName() const = 0;

    // get/set ADB name (shown in the ADB tree)
  virtual void SetName(const String& desc) = 0;
  String GetName() const override = 0;

    // get/set the book description (shown in the ADB properties dialog)
  virtual void SetDescription(const String& desc) = 0;
  String GetDescription() const override = 0;

    // get the total number of enters (for information purposes only, may be
    // not supported, especially for non local books)
  virtual size_t GetNumberOfEntries() const = 0;

    // is this address book local (see comments before the class declaration)?
  virtual bool IsLocal() const = 0;

    // can we edit it?
  virtual bool IsReadOnly() const = 0;

    // return a number changing whenever anything in the book changes or 0 if
    // this is not supported: in the latter case lookups in this book can't
    // use the index and are much slower
  virtual unsigned long GetGeneration() const { return 0; }

    // get the index used for fast lookups in this book, (re)creating it if
    // necessary, or nullptr if the book doesn't support generations
    //
    // this is implemented in AdbManager.cpp and only used there
  const AdbLookupIndex *GetLookupIndex();

    // return true if the entries of this book support AdbEntry::AddFolder()
    //
    // if they do, autocollected addresses are stored in the book root and the
    // folder in which they were collected is added to them, otherwise they
    // are stored in the subgroups named after the folders
  virtual bool SupportsFolders() const { return false; }

    // return true if this book implements Lookup() and GetEntriesToIgnore(),
    // in which case they are used instead of the lookup index
  virtual bool HasLookup() const { return false; }

    // look up the entries matching the given string (see AdbEntry::Matches()
    // for the meaning of where and how parameters) in the group with the
    // given path, using '/' as separator, or in the entire book if it's
    // empty, and its subgroups
    //
    // the entries with AdbField_ExpandPriority of -1 must not be returned
    // and all the results must be in the same order as a recursive search of
    // the group would find them, i.e. entries in the subgroups first, in the
    // order of GetGroupNames(), followed by the entries of the group itself,
    // in the order of GetEntryNames()
    //
    // if groups is non-null, it is filled with all the groups under the given
    // path whose names start with the given string (case-insensitively),
    // also in the same order as a recursive search would find them: notice
    // that the book itself is not included in it and that the caller must
    // DecRef() the groups
    //
    // this is only called if HasLookup() returns true
  virtual void Lookup(const String& /* what */,
                      int /* where */,
                      int /* how */,
                      const String& /* path */,
                      std::vector<AdbLookupResult>& /* results */,
                      std::vector<AdbEntryGroup *> * /* groups */) { }

    // add the descriptions (see AdbEntry::GetDescription()) of all entries
    // with AdbField_ExpandPriority of -1, which are never used for expansion
    //
    // this is only called if HasLookup() returns true
  virtual void GetEntriesToIgnore(wxSortedArrayString& /* descs */) { }

  // operations
    // flush changes to the persistent storage
  virtual bool Flush() { return true; }

protected:
  // both ctor and dtor are defined out of line because the index type is
  // only declared here
  AdbBook();
  virtual ~AdbBook();

private:
  std::unique_ptr<AdbLookupIndex> m_lookupIndex;
};

#endif  //_ADBBOOK_H
