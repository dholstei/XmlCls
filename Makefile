#
#	XmlCls - XML classes
#	Programmer: Danny Holstein
#
#	XmlCls.a      - static C++ library (XmlCls.o, Error.o, base64.o)
#	libXmlCls.so  - C ABI facade (XmlClsLib.o) + all of XmlCls.a; loaded by XmlCls.py via CDLL()
#	                and linkable by C/C++ consumers with "-L<dir> -lXmlCls"
#
#	make version  - compare the source headers with the local shared library
#	make check    - run the C version check and the C++ suite
#
#	make install [PREFIX=/usr/local] [LIBDIR=$(PREFIX)/lib] [INCLUDEDIR=$(PREFIX)/include] [DESTDIR=]
#	make uninstall (same variables)
#
LOG?=Install.log	#	Use Linux "logger" command to send logging info to this file
ifeq (null,$(shell if ls -l /dev/log  2>/dev/null > /dev/null ; then echo system; else echo null; fi))
	LOGGER?={ read LOGMSG && echo "[$@: `date`]" $$LOGMSG | tee -a $(LOG); }
else
	LOGGER?=logger --tag "[$@: `date`]" -s 2>&1 | tee -a $(LOG)
endif
CXX=g++
ifeq ($(SANITIZE),1)
    DEBUG += -g -O0 -fsanitize=address,undefined -fno-omit-frame-pointer

    DUMMY := $(shell echo 'SANITIZE enabled (ASan/LSan/UBSan)' | $(LOGGER) >&2)
    DUMMY := $(shell echo 'Run: ASAN_OPTIONS=detect_leaks=1:malloc_context_size=12 LSAN_OPTIONS=report_objects=0 ./test' | $(LOGGER) >&2)
else
    DEBUG += -O2
endif
CXXFLAGS=$(DEBUG) -std=c++17 -fpermissive -Wno-write-strings -fPIC

BASE64_DIR?=../cpp-base64

INCLUDES:=-I/usr/include/libxml2
INCLUDES:=$(INCLUDES) -I/usr/include
INCLUDES:=$(INCLUDES) -I./ -I$(BASE64_DIR)
LDFLAGS=$(DEBUG)
LDLIBS:=-lcrypto -lxml2

#	Install locations (GNU conventions; DESTDIR is for staged/package installs)
PREFIX?=/usr/local
LIBDIR?=$(PREFIX)/lib
INCLUDEDIR?=$(PREFIX)/include
INSTALL?=install
LDCONFIG?=ldconfig

XMLCLS_STATIC := XmlCls.a
XMLCLS_SHARED := libXmlCls.so
XMLCLS_HEADERS := XmlCls.h Error.h XmlClsVersion.h

all: $(XMLCLS_STATIC) $(XMLCLS_SHARED) test

#	Static C++ library.  No "lib" prefix, so link it by path (or -l:XmlCls.a), never by -lXmlCls.
#	base64 is folded in (as CMake does), so consumers need only -lxml2 (and -lcrypto).
$(XMLCLS_STATIC): XmlCls.o Error.o base64.o
	@if rm -f $@ && ar rcs $@ $^;\
		then echo "--- Build $@: Success ---" | $(LOGGER) ;\
		else echo "--- Build $@: FAILURE! ---" | $(LOGGER) ; exit 1; fi

#	Shared library: C ABI facade plus the whole static library, so the C++ API is exported too.
$(XMLCLS_SHARED): XmlClsLib.o $(XMLCLS_STATIC)
	@if $(CXX) -shared -Wl,-soname,$@ -o $@ XmlClsLib.o -Wl,--whole-archive $(XMLCLS_STATIC) -Wl,--no-whole-archive $(LDFLAGS) $(LDLIBS);\
		then echo "--- Build \"$@\": Success ---" | $(LOGGER) ;\
		else echo "--- Build \"$@\": FAILURE! ---" | $(LOGGER) ; exit 1; fi

XmlCls.o: $(XMLCLS_HEADERS) $(BASE64_DIR)/base64.h

XmlClsLib.o: XmlClsLib.cpp $(XMLCLS_HEADERS)
	@if $(CXX) $(CPPFLAGS) $(CXXFLAGS) $(INCLUDES) -c $< -o $@;\
		then echo "--- Build \"$@\": Success ---" | $(LOGGER) ;\
		else echo "--- Build \"$@\": FAILURE! ---" | $(LOGGER) ; exit 1; fi

base64.o: $(BASE64_DIR)/base64.cpp $(BASE64_DIR)/base64.h
	@if $(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@;\
		then echo "--- Compile $<: Success ---" | $(LOGGER) ;\
		else echo "--- Compile $<: FAILURE! ---" | $(LOGGER) ; exit 1; fi

#	Test links the way consumers do: -lXmlCls.  rpath $ORIGIN finds libXmlCls.so next to ./test.
test: test.cpp $(XMLCLS_SHARED) $(XMLCLS_HEADERS) $(BASE64_DIR)/base64.h
	@if $(CXX) $(CXXFLAGS) $(INCLUDES) -o $@ $< -L. -lXmlCls -Wl,-rpath,'$$ORIGIN' $(LDFLAGS) $(LDLIBS);\
		then echo "--- Build \"$@\": Success ---" | $(LOGGER) ;\
		else echo "--- Build \"$@\": FAILURE! ---" | $(LOGGER) ; exit 1; fi

%.o:	%.cpp %.h
	@if $(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@;\
		then echo "--- Compile $< $*.h: Success ---" | $(LOGGER) ;\
		else echo "--- Compile $< $*.h: FAILURE! ---" | $(LOGGER) ; exit 1; fi

#	ldconfig refreshes the loader cache for a live root install; skipped for DESTDIR (staged) or non-root installs.
install: $(XMLCLS_STATIC) $(XMLCLS_SHARED)
	@if $(INSTALL) -d "$(DESTDIR)$(LIBDIR)" "$(DESTDIR)$(INCLUDEDIR)";\
		then echo "--- $@: directories $(DESTDIR)$(LIBDIR) $(DESTDIR)$(INCLUDEDIR): Success ---" | $(LOGGER) ;\
		else echo "--- $@: directories $(DESTDIR)$(LIBDIR) $(DESTDIR)$(INCLUDEDIR): FAILURE! ---" | $(LOGGER) ; exit 1; fi
	@if $(INSTALL) -m 644 $(XMLCLS_STATIC) "$(DESTDIR)$(LIBDIR)/";\
		then echo "--- $@: $(DESTDIR)$(LIBDIR)/$(XMLCLS_STATIC): Success ---" | $(LOGGER) ;\
		else echo "--- $@: $(DESTDIR)$(LIBDIR)/$(XMLCLS_STATIC): FAILURE! ---" | $(LOGGER) ; exit 1; fi
	@if $(INSTALL) -m 755 $(XMLCLS_SHARED) "$(DESTDIR)$(LIBDIR)/";\
		then echo "--- $@: $(DESTDIR)$(LIBDIR)/$(XMLCLS_SHARED): Success ---" | $(LOGGER) ;\
		else echo "--- $@: $(DESTDIR)$(LIBDIR)/$(XMLCLS_SHARED): FAILURE! ---" | $(LOGGER) ; exit 1; fi
	@if $(INSTALL) -m 644 $(XMLCLS_HEADERS) "$(DESTDIR)$(INCLUDEDIR)/";\
		then echo "--- $@: headers $(XMLCLS_HEADERS) -> $(DESTDIR)$(INCLUDEDIR): Success ---" | $(LOGGER) ;\
		else echo "--- $@: headers $(XMLCLS_HEADERS) -> $(DESTDIR)$(INCLUDEDIR): FAILURE! ---" | $(LOGGER) ; exit 1; fi
	@if [ -n "$(DESTDIR)" ]; then echo "--- $@: DESTDIR set, $(LDCONFIG) skipped ---" | $(LOGGER) ;\
		elif [ "`id -u`" != 0 ]; then echo "--- $@: not root, $(LDCONFIG) skipped ---" | $(LOGGER) ;\
		elif $(LDCONFIG);\
		then echo "--- $@: $(LDCONFIG): Success ---" | $(LOGGER) ;\
		else echo "--- $@: $(LDCONFIG): FAILURE! ---" | $(LOGGER) ; exit 1; fi

uninstall:
	@if rm -fv "$(DESTDIR)$(LIBDIR)/$(XMLCLS_STATIC)" "$(DESTDIR)$(LIBDIR)/$(XMLCLS_SHARED)" $(addprefix "$(DESTDIR)$(INCLUDEDIR)/,$(addsuffix ",$(XMLCLS_HEADERS)));\
		then echo "--- $@: Success ---" | $(LOGGER) ;\
		else echo "--- $@: FAILURE! ---" | $(LOGGER) ; exit 1; fi
	@if [ -n "$(DESTDIR)" ]; then echo "--- $@: DESTDIR set, $(LDCONFIG) skipped ---" | $(LOGGER) ;\
		elif [ "`id -u`" != 0 ]; then echo "--- $@: not root, $(LDCONFIG) skipped ---" | $(LOGGER) ;\
		elif $(LDCONFIG);\
		then echo "--- $@: $(LDCONFIG): Success ---" | $(LOGGER) ;\
		else echo "--- $@: $(LDCONFIG): FAILURE! ---" | $(LOGGER) ; exit 1; fi

# Check the actual shared library from a plain C client.
test_version: test_version.c XmlClsVersion.h $(XMLCLS_SHARED)
	@if $(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $< -L. -lXmlCls -Wl,-rpath,'$$ORIGIN' $(LDFLAGS);\
		then echo "--- Link C version check $@: Success ---" | $(LOGGER) ;\
		else echo "--- Link C version check $@: FAILURE! ---" | $(LOGGER) ; exit 1; fi

version: test_version
	@./test_version
	@if test -e .git && revision=$$(git rev-parse --verify HEAD 2>/dev/null); then \
		echo "XmlCls checkout HEAD $$revision" | $(LOGGER); \
	else echo "XmlCls checkout HEAD unavailable" | $(LOGGER); fi

check: test version
	@./test

clean:
	@if rm -fv *.a *.o *.so test test_version;\
		then echo "--- $@: Success ---" | $(LOGGER) ;\
		else echo "--- $@: FAILURE! ---" | $(LOGGER) ; exit 1; fi

.PHONY: all install uninstall clean version check
