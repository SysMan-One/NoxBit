TEMPLATE = app
CONFIG += console
CONFIG -= app_bundle
CONFIG -= qt

CONFIG(release, debug|release)	{
		LIBS	+= -static -static-libgcc
} else	{
	DEFINES	+=_DEBUG=1 __TRACE__=1
}


LIBS	+= -lpthread -lcrypto


INCLUDEPATH	+= ../

SOURCES += \
    STM-TTracker.c \
     ../StarLet.c

HEADERS += \
    ../StarLet.h
