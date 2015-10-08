TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

SOURCES += \
    STM-agent.c \
    ../../StarLet.c

HEADERS += \
    ../../StarLet.h

LIBS += -lpthread -lrt

INCLUDEPATH += ../../
