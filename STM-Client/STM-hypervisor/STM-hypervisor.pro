TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt
CONFIG += -static

SOURCES += \
    STM-hypervisor.cpp \
    ../../StarLet.c

HEADERS += \
    ../../StarLet.h


INCLUDEPATH += ../../

LIBS += -static -static-libgcc
