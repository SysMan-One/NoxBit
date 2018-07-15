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


if (linux-g++-32):{
	message(Building x86/32 bit )
	QMAKE_CFLAGS	= -m32
	QMAKE_CXXFLAGS	= -m32
	QMAKE_LFLAGS	= -m32
	CONFIG	+= warn_off

	LIBS		+= -L/noxbit/i386/lib/
	INCLUDEPATH	+= /noxbit/i386/include/
	DEFINES		+= __ARCH__NAME__=\\\"i386\\\"
	DEFINES		+= __AGENT__CODE__=\\\"STM3\\\"
}
if (linux-g++-64):{
	message(Building x86/64 bit )
	QMAKE_CFLAGS	= -m64
	QMAKE_CXXFLAGS	= -m64
	QMAKE_LFLAGS	= -m64
	DEFINES		+= __ARCH__NAME__=\\\"x86_64\\\"
	DEFINES		+= __AGENT__CODE__=\\\"STMU\\\"
}

#CONFIG(debug, debug|release) {
#	LIBS		+= -pthread -lboost_system -ltorrent-rasterbar
	DEFINES	+= _DEBUG=1 __TRACE__=1
#} else {
	CONFIG		+= -static
	LIBS		+= -static -static-libgcc -pthread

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
#}
