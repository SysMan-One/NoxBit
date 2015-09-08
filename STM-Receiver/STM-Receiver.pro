TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

LIBS	+= -lpthread

INCLUDEPATH	+= ../

SOURCES += \
    STM-Receiver.c \
    ../sha1.c \
    ../bencode.c \
    ../StarLet.c

HEADERS += \
    ../sha1.h \
    ../bencode.h \
    ../ssdef.h \
    ../libdef.h \
    ../StarLet.h
