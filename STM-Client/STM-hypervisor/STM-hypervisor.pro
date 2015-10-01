TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

SOURCES += \
    STM-hypervisor.cpp \
    ../../StarLet.c

HEADERS += \
    ../../StarLet.h \
    ../../STM-defines.h


INCLUDEPATH += /media/sf_Works/Demos/Streaming-System
