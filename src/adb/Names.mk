# Names.mk for adb directory
# $Id$

# collect the names
SRC :=	$(patsubst .src/%,%,$(wildcard .src/adb/*.cpp))
MOD :=	$(wildcard .src/adb/Import*.cpp) $(wildcard .src/adb/Export*.cpp)
MOD :=	$(patsubst .src/%,%,$(MOD))

# correct the names
SRC :=	$(filter-out $(MOD), $(SRC))
MOD :=	$(filter-out adb/ImportEudora.cpp, $(MOD))

MSGSRC	+= $(SRC) $(MOD)
MOBJS	+= $(SRC:.cpp=.o)
MSOS	+= $(MOD:.cpp=.so)
