TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

SOURCES += \
    STM-downloader.cpp \
    STM-hypervisor.cpp \
    ../StarLet.c \
    STM-agent.cpp

HEADERS += \
    STM-defines.h \
    ../StarLet.h

LIBS += -lpthread
