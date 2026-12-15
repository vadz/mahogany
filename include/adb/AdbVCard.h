///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   include/adb/AdbVCard.h
// Purpose:     Conversion between ADB entries and vCard objects
// Author:      Vadim Zeitlin
// Created:     2026-12-10
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#ifndef M_ADB_ADBVCARD_H_
#define M_ADB_ADBVCARD_H_

#include "adb/AdbEntryData.h"
#include "adb/VCard.h"

/**
   Convert the entry data to a vCard.

   The conversion is lossless, i.e. AdbEntryFromVCard() returns exactly the
   same data for the card created by this function, see doc/adb-sync.md for
   the description of the mapping between the fields and vCard properties.
 */
vCard::Card AdbEntryToVCard(const AdbEntryData& data);

/**
   Create the entry data from a vCard.

   This works with the cards created by AdbEntryToVCard() as well as those
   created by other programs, which may lack some fields or contain
   properties not supported by Mahogany: these properties are ignored.

   As the nick name is used as the entry key, it is always set: if the card
   doesn't have NICKNAME, the full name or, if it is empty too, the primary
   e-mail address are used instead.
 */
AdbEntryData AdbEntryFromVCard(const vCard::Card& card);

#endif // M_ADB_ADBVCARD_H_
