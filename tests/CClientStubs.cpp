///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   tests/CClientStubs.cpp
// Purpose:     Stubs for the c-client callbacks
// Author:      Vadim Zeitlin
// Created:     2026-12-17
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

// c-client requires the application to define these callbacks, which are
// implemented in MailFolderCC.cpp in the program itself. The tests only use
// the c-client functions which don't involve mail streams, such as the
// encoding and decoding ones, so the callbacks are never called and do
// nothing, except for the ones reporting errors.

#include "Mpch.h"
#include "Mcommon.h"
#include "Mcclient.h"

#include <cstdio>
#include <cstdlib>

extern "C"
{

void mm_searched(MAILSTREAM*, unsigned long) { }
void mm_exists(MAILSTREAM*, unsigned long) { }
void mm_expunged(MAILSTREAM*, unsigned long) { }
void mm_flags(MAILSTREAM*, unsigned long) { }
void mm_notify(MAILSTREAM*, char*, long) { }
void mm_list(MAILSTREAM*, int, char*, long) { }
void mm_lsub(MAILSTREAM*, int, char*, long) { }
void mm_status(MAILSTREAM*, char*, MAILSTATUS*) { }
void mm_dlog(char*) { }
void mm_login(NETMBX*, char*, char*, long) { }
void mm_critical(MAILSTREAM*) { }
void mm_nocritical(MAILSTREAM*) { }

void mm_log(char* string, long errflg)
{
   if ( errflg == ERROR )
      fprintf(stderr, "c-client error: %s\n", string);
}

long mm_diskerror(MAILSTREAM*, long, long)
{
   // Abort the operation.
   return 1;
}

void mm_fatal(char* string)
{
   fprintf(stderr, "c-client fatal error: %s\n", string);
   abort();
}

} // extern "C"
