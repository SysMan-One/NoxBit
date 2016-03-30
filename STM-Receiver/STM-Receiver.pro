TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

CONFIG(release, debug|release)	{
		LIBS	+= -static -static-libgcc
}


LIBS	+= -lpthread -lcrypto

INCLUDEPATH	+= ../
INCLUDEPATH	+= ../STM-QInfo/

SOURCES += \
    STM-Receiver.c \
     ../StarLet.c \
	../STM-QInfo/STM-QInfo.c

HEADERS += \
    ../ssdef.h \
    ../libdef.h \
    ../StarLet.h \
    ../ipdef.h \
    ../tordef.h \
	STM-QInfo.h
