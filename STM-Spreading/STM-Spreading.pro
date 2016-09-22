TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt


CONFIG(release, debug|release)	{
		LIBS	+= -static -static-libgcc
}


LIBS	+= -lpthread

INCLUDEPATH	+= ../


SOURCES += \
	STM-Spreading.c \
        ../StarLet.c


HEADERS += ../StarLet.h
