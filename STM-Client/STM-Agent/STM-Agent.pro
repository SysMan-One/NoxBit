TEMPLATE= app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt
CONFIG += debug_and_release


INCLUDEPATH += ../../

SOURCES += \
    STM-agent.c \
    ../../StarLet.c

HEADERS += \
    ../../StarLet.h

LIBS	+= -pthread

CONFIG (debug, debug|release) {
	DEFINES	+= _DEBUG=1 __TRACE__=1
#	LIBS	+= -lpthread -lrt
}
else {
	DEFINES	+= _DEBUG=1 __TRACE__=1
	CONFIG	+= -static
	LIBS	+= -static -static-libgcc
}
