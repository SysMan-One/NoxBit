TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

SOURCES += \
    STM-hypervisor.cpp \
    ../../StarLet.c

HEADERS += \
    ../../StarLet.h


INCLUDEPATH += ../../

LIBS += -lpthread

