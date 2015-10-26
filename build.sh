#!/bin/bash 

#
#
#


INCS="-I ./"
EXES="./MIPSel-bin"

CC="/usr/bin/./mipsel-linux-gnu-gcc"
CPP="/usr/bin/./mipsel-linux-gnu-g++"

LINK="-lpthread -lrt -static"

makeexe	()
{

	echo	"-------------------------------------------------------"
	echo  "$1" "$2" "$INCS" "$LINK"


	$1 $2 $INCS $LINK
}


#	makeexe	$CC "./STM-Client/STM-Agent/STM-agent.c ./StarLet.c -o $EXES/STM-Agent"
	makeexe $CPP "./STM-Client/STM-Hypervisor/STM-hypervisor.cpp ./StarLet.c -o $EXES/STM-Hypervisor"

