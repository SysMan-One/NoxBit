TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

SOURCES += \
    STM-agent.cpp \
    STM-downloader.cpp \
    STM-hypervisor.cpp \
    ../__Utils.c

HEADERS += \
    STM-defines.h \
    ../__Utils.h

LIBS += -lpthread

#INCLUDEPATH	+= ../
