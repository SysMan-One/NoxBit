TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

QMAKE_LFLAGS += -static -static-libgcc
LIBS	+= -static-libgcc

LIBS	+= -lpthread -lcrypto

INCLUDEPATH	+= ../

SOURCES += \
    STM-Receiver.c \
    ../bencode.c \
    ../StarLet.c

HEADERS += \
    ../bencode.h \
    ../ssdef.h \
    ../libdef.h \
    ../StarLet.h
