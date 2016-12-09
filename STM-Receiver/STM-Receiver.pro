TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG	+= debug_and_release

CONFIG(debug, debug|release) {
	DEFINES	+=_DEBUG=1 __TRACE__=1
} else {
	#LIBS	+= -static -static-libgcc
}

LIBS	+= -lpthread -lcrypto

INCLUDEPATH	+= ../
INCLUDEPATH	+= ../STM-QInfo2/

SOURCES += \
    STM-Receiver.c \
     ../StarLet.c \
	../STM-QInfo2/STM-QInfo.c

HEADERS += \
    ../ssdef.h \
    ../StarLet.h \
	STM-QInfo.h
