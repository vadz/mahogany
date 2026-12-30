///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   include/adb/AdbMessage.h
// Purpose:     Messages used for storing ADB entries on the server
// Author:      Vadim Zeitlin
// Created:     2026-12-17
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#ifndef M_ADB_ADBMESSAGE_H_
#define M_ADB_ADBMESSAGE_H_

#include "adb/AdbEntryData.h"

#include <optional>
#include <string>

/**
   Identifier of an entry version stored in the Message-ID of its message.

   See the "Server format" section of doc/adb-sync.md.
 */
struct AdbMessageId
{
   /// Unique identifier of the entry, i.e. AdbEntryMetadata::id.
   String id;

   /// Revision of the entry, as returned by AdbGetEntryRevision().
   std::optional<time_t> rev;

   bool operator==(const AdbMessageId&) const = default;
};

/**
   Return the revision of the entry used for synchronization.

   This is its modification time or, if it is unknown, as for the entries
   imported from the .adb files, its creation time. If neither is known,
   nothing is returned and the entry is considered to be older than any
   other version of it.
 */
std::optional<time_t> AdbGetEntryRevision(const AdbEntryMetadata& meta);

/**
   Return the Message-ID header value for the given entry version.

   The returned string includes the angle brackets, e.g.
   "<01a25cdc-29d1-70ef-95fd-2dd52580ffdb.20261209T192726Z@mahogany>". If the
   revision is unknown, the Unix epoch is used for it.

   The id must be non-empty. Any characters in it other than ASCII letters,
   digits, "-" and "_" are escaped as "=XX", where XX are the hexadecimal
   digits of the bytes of their UTF-8 representation.
 */
String AdbFormatMessageId(const AdbMessageId& msgid);

/**
   Parse the Message-ID header value created by AdbFormatMessageId().

   @return the parsed id or nothing if the Message-ID wasn't created by
      AdbFormatMessageId(), i.e. this is not a message containing an entry
 */
std::optional<AdbMessageId> AdbParseMessageId(const String& messageId);

/**
   Create the message storing the entry on the server.

   The message contains the entry as a vCard and its id and revision are
   also stored in its Message-ID.

   @param data the entry, its id must be non-empty
   @return the message text, using only 7-bit characters and CRLF line
      endings
 */
std::string AdbEntryToMessage(const AdbEntryData& data);

/**
   Get the entry from the message created by AdbEntryToMessage().

   The id and revision of the entry are always taken from the Message-ID of
   the message, as synchronization relies on them being the same as the ones
   in it. They should be the same as in the vCard, but if they're not, e.g.
   because the vCard was edited by another program, a warning is logged.

   @param message the full message text, with either CRLF or LF line endings
   @return the entry or nothing if the message doesn't contain a valid entry,
      the error is logged in this case
 */
std::optional<AdbEntryData> AdbEntryFromMessage(const std::string& message);

#endif // M_ADB_ADBMESSAGE_H_
