TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

SOURCES += \
    STM-agent.cpp \
    STM-downloader.cpp \
    STM-hypervisor.cpp \
    ../StarLet.c

HEADERS += \
    STM-defines.h \
    ../StarLet.h

LIBS += -lpthread
