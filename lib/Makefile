###############################################################################
# Project:     M
# File name:   lib/Makefile
# Purpose:     Makefile for 3rd party libraries used by Mahogany
# Author:      Vadim Zeitlin
# Modified by:
# Created:     2004-05-01
# CVS-ID:      $Id$
# Copyright:   (c) 2004 Vadim Zeitlin <vadim@wxwindows.org>
# Licence:     M license
###############################################################################

include ../makeopts

ifdef USE_DSPAM
SUB_DIRS := compface dspam imap
else
SUB_DIRS := compface imap
endif

# SQLite is built from the amalgamated sources in the submodule directly
# here, as we can't add a makefile to the submodule.
#
# Use the same options as in CMakeLists.txt, see the comments there.
SQLITE_DEFINES := \
	-DSQLITE_DQS=0 \
	-DSQLITE_ENABLE_FTS5 \
	-DSQLITE_DEFAULT_MEMSTATUS=0 \
	-DSQLITE_LIKE_DOESNT_MATCH_BLOBS \
	-DSQLITE_OMIT_DEPRECATED \
	-DSQLITE_OMIT_LOAD_EXTENSION \
	-DSQLITE_OMIT_SHARED_CACHE

SQLITE_LIBRARY := libsqlite3.a

all: $(SQLITE_LIBRARY)

all clean:
	set -e; for i in $(SUB_DIRS); do $(MAKE) -C $$i -f Makefile.M $@; done

$(SQLITE_LIBRARY): .src/sqlite3/sqlite3.c
	$(CC) -c $(CFLAGS) -fvisibility=hidden $(SQLITE_DEFINES) -o sqlite3.o $<
	ar rc $@ sqlite3.o
	-ranlib $@

clean: clean-sqlite

clean-sqlite:
	rm -f sqlite3.o $(SQLITE_LIBRARY)

install:
	@true

.PHONY: all clean clean-sqlite
