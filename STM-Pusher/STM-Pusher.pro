TEMPLATE	= app
CONFIG	+= console
CONFIG	-= app_bundle
CONFIG	-= qt
CONFIG	+= debug_and_release

INCLUDEPATH	+= ../

SOURCES += \
    STM-Pusher.cpp\
    ../StarLet.c

HEADERS += \
    ../StarLet.h

INCLUDEPATH += /usr/local/include
DEPENDPATH += /usr/local/include

SYSLIB		= /usr/lib/x86_64-linux-gnu
USERLIB		= /usr/local/lib

CONFIG(debug, debug|release) {
	LIBS		+= -lpthread -lboost_system -ltorrent-rasterbar
	DEFINES	+= _DEBUG=1 __TRACE__=1
} else {
	CONFIG		+= -static
	LIBS		+= -static -static-libgcc -pthread

	LIBS		+= -pthread

	INCLUDEPATH += $$SYSLIB
	DEPENDPATH += $$SYSLIB

	#libTorrent
	LIBS += -L$$USERLIB/ -ltorrent-rasterbar
	PRE_TARGETDEPS += $$USERLIB/libtorrent-rasterbar.a

	#Boost
	LIBS += -L$$SYSLIB/ -lboost_system
	PRE_TARGETDEPS += $$SYSLIB/libboost_system.a

	#SSL
	LIBS += -L$$SYSLIB/ -lssl
	PRE_TARGETDEPS += $$SYSLIB/libssl.a

	#lcrypto
	LIBS += -L$$SYSLIB/ -lcrypto
	PRE_TARGETDEPS += $$SYSLIB/libcrypto.a

	#ldl
	LIBS += -L$$SYSLIB/ -ldl
	PRE_TARGETDEPS += $$SYSLIB/libdl.a
}
