# Names.mk for modules directory
# $Id$
#
# To create a new module for Mahogany, simply start from Mdummy.cpp
# and modify it. Save your Module's source in this directory and run
# make. The Makefile will find it automatically, there is no need to
# edit this file.
#######################################################################

include $(wildcard .src/modules/*/Names.mk) $(wildcard $(patsubst .src/%/Names.mk,%/*.d,$(wildcard .src/modules/*/Names.mk)))

SRC	:= $(patsubst .src/%,%,$(wildcard .src/modules/*.cpp))

# unfortunately Calendar.cpp doesn't work any more (if it ever has, I'm not
# even sure about it) and I prefer to disable even building it until I have
# time to look at it in details
SRC	:=	$(filter-out modules/Calendar.cpp, $(SRC))

MOD	:= $(SRC:.cpp=.so)

MSOS	+= $(MOD)

MSGSRC	+= $(SRC)

CLEAN	+= modules/*.exe
