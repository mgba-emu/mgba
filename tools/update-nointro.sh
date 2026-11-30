#!/bin/bash
set -xo pipefail
RES=$(realpath $(dirname $0)/../res)
CONSOLES=(
	"No-Intro/Nintendo - Game Boy Advance"
	"No-Intro/Nintendo - Game Boy Advance (Multiboot)"
	"No-Intro/Nintendo - Game Boy Advance (Video)"
	"No-Intro/Aftermarket/Nintendo - Game Boy Advance (Aftermarket)"
	"No-Intro/Aftermarket/Nintendo - Game Boy Advance (Video) (Aftermarket)"
	"No-Intro/Nintendo - Game Boy"
	"No-Intro/Aftermarket/Nintendo - Game Boy (Aftermarket)"
	"No-Intro/Nintendo - Game Boy Color"
	"No-Intro/Aftermarket/Nintendo - Game Boy Color (Aftermarket)"
)

# Download and build datutil if not present
# Can't distribute prebuilt for copyright reasons
if [ ! -x datutil ]; then
	set -e
	curl -sLOC - http://www.logiqx.com/Tools/DatUtil/dutil246.zip
	curl -sLOC - http://www.logiqx.com/Tools/DatLib/datlib236.zip
	mkdir -p dutil/dev/datlib
	unzip -qq dutil246.zip -d dutil
	unzip -qq datlib236.zip -d dutil/dev/datlib
	cd dutil
	make -j1 LOGIQX=. dlmaketree maketree > /dev/null
	make LOGIQX=. EXT= UPX='@#' > /dev/null 2> /dev/null
	mv datutil $OLDPWD
	cd $OLDPWD
	rm -rf dutil dutil246.zip datlib236.zip
	set +e
fi

truncate -s0 $RES/nointro.dat
for CONSOLE in "${CONSOLES[@]}"; do
	IN="$CONSOLE (20??????-??????).dat"
	unzip -qp nointro.zip "$IN" > console.dat
	./datutil -f clrmamepro -o tmp.dat console.dat > /dev/null
	cat tmp.dat >> $RES/nointro.dat
	rm console.dat tmp.dat
done
unix2dos -q $RES/nointro.dat
