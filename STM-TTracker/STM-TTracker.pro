TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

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


CONFIG(release, debug|release)	{
		LIBS	+= -static -static-libgcc
} else	{
	DEFINES	+=_DEBUG=1 __TRACE__=1
}


LIBS	+= -lpthread -lcrypto


INCLUDEPATH	+= ../

SOURCES += \
    STM-TTracker.c \
     ../StarLet.c

HEADERS += \
    ../StarLet.h
