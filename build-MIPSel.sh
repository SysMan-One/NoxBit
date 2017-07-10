#!/bin/bash
#


set	-v
set	-x


INCS="-I ./"
INCS +="-I ./STM-QInfo2"

INCS +="-I ./ -I /home/sysman/Downloads/boost_1_59_0 -I /home/sysman/Downloads/libtorrent-rasterbar-1.0.6/include"

EXES="./MIPSel-bin"

CC="/usr/toolchain-mipsel_gcc4.1.2/bin/mipsel-linux-gcc"
CPP="/usr/toolchain-mipsel_gcc4.1.2/bin/mipsel-linux-g++"

LINK="-pthread -lrt"
LINK +="/home/sysman/Downloads/boost_1_59_0/stage/lib/libboost_system.a"
LINK +="/home/sysman/Downloads/libtorrent-rasterbar-1.0.6/src/.libs/libtorrent-rasterbar.a"
LINK +="-static"


makeexe	()
{

	echo	"-------------------------------------------------------"
	echo  "$1" "$2" "$INCS" "$LINK"


	$1 $2 $INCS $LINK
}


	echo	"$LINK"


	makeexe	$CC "./STM-Client/STM-Agent/STM-agent.c ./StarLet.c -o $EXES/STM-Agent"
	makeexe $CC "./STM-Client/STM-Hypervisor/STM-hypervisor.c ./StarLet.c -o $EXES/STM-Hypervisor"
	makeexe $CPP "./STM-Client/STM-Downloader/STM-downloader.cpp ./StarLet.c ./STM-RPC/STM_Reqs_clnt.c ./STM-RPC/STM_Reqs_xdr.c -o $EXES/STM-Downloader"

