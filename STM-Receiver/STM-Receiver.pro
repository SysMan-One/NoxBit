TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

LIBS	+= -lpthread

INCLUDEPATH	+= ../

SOURCES += \
    STM-Receiver.c \
    ../__Utils.c \
    ../sha1.c \
    ../bencode.c

HEADERS += \
    ../__Utils.h \
    ../sha1.h \
    ../bencode.h \
    ../ssdef.h \
    ../libdef.h
