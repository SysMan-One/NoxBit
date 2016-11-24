TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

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
