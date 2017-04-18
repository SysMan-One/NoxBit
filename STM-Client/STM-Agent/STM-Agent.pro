TEMPLATE= app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt
CONFIG += debug_and_release

#http://doc.qt.io/qt-5/qmake-test-function-reference.html
#QMAKESPEC=/usr/lib/x86_64-linux-gnu/qt5/mkspecs/linux-g++-32
#QMAKESPEC=/usr/lib/x86_64-linux-gnu/qt5/mkspecs/linux-g++-64

#message ($$QMAKESPEC)

if (linux-arm-gnueabi-g++):{
	message(Building ARM(el) )
	QMAKE_FLAGS	= 
}

if (linux-*-g++):{
	message(Building MIPS(el)/32 )
	CONFIG	+= warn_off

	LIBS		+= -L/noxbit/armel/lib/
	INCLUDEPATH	+= /noxbit/armel/inlcude
}
if (linux-g*32):{
	message(Building x86/32 bit )
	QMAKE_CFLAGS	= -m32
	QMAKE_CXXFLAGS	= -m32
	QMAKE_LFLAGS	= -m32
	CONFIG	+= warn_off

	LIBS		+= -L/noxbit/i386/lib/
	INCLUDEPATH	+= /noxbit/i386/include
}
if (linux-g*64):{
	message(Building x86/64 bit )
	QMAKE_CFLAGS = -m64
	QMAKE_CXXFLAGS = -m64
	QMAKE_LFLAGS = -m64
}


INCLUDEPATH += ../../

SOURCES += \
    STM-agent.c \
    ../../StarLet.c

HEADERS += \
    ../../StarLet.h

LIBS	+= -pthread

CONFIG (debug, debug|release) {
	DEFINES	+= _DEBUG=1 __TRACE__=1
}
else {
	#CONFIG	+= warn_off
	DEFINES	+= _DEBUG=1 __TRACE__=1
	CONFIG	+= -static
	LIBS	+= -static -static-libgcc
}
