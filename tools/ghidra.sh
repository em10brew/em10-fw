#!/bin/sh
# ghidra.sh setup|mcp|serve|stop|gui|decompile — block 00 in Ghidra, with ghidra-mcp on
# top. Needs ghidra, a JDK 21, uv, sqlite3, curl and what ./setup.sh builds.
#   setup  install the MN103 language and GhidraMCP into Ghidra's user
#          settings, then import and analyse block 00 into ghidra/em10.gpr
#   mcp    what .mcp.json runs: the headless server if it isn't up, then the
#          stdio bridge
#   serve  the headless server in the foreground
#   stop   save and stop the server; it holds the project lock
#   gui    stop the server and open the project in Ghidra
#   decompile  the decompiler's C for every function into disasm/c, through
#          the server when it is up
set -eu
cd "$(dirname "$0")/.."
G=${GHIDRA_INSTALL_DIR:-/opt/ghidra}
V=${VENDOR:-$HOME/code/vendor}
MN103=f89c1f469f07df31afea5dbf9e7c9057deba7b4a	# txt231/GhidraMn10300
MCP=9cc29c0f1efb6c63a7d6898c9a23aff39397f992	# bethington/ghidra-mcp
prop() { sed -n "s/^application\.$1=//p" "$G/Ghidra/application.properties"; }
E=${XDG_CONFIG_HOME:-$HOME/.config}/ghidra/ghidra_$(prop version)_$(prop release.name)/Extensions
# one project for the main checkout and every worktree of it
P=$(dirname "$(git rev-parse --path-format=absolute --git-common-dir)")/ghidra
BIN=00.main-code-01.bin

fetch() {
	[ -d "$V/$1" ] || git clone -q "https://github.com/$2" "$V/$1"
	git -C "$V/$1" checkout -q --detach "$3" 2>/dev/null ||
		{ git -C "$V/$1" fetch -q origin "$3" && git -C "$V/$1" checkout -q --detach "$3"; }
}

# the server's JVM, or nothing: the pid file names its session leader
jvm() { [ -f "$P/server.pid" ] && pgrep -s "$(cat "$P/server.pid")" -x java; }
sock() { echo "${XDG_RUNTIME_DIR:-/tmp}/ghidra-mcp/ghidra-$1.sock"; }

setup() {
	fetch GhidraMn10300 txt231/GhidraMn10300 $MN103
	fetch ghidra-mcp bethington/ghidra-mcp $MCP
	L=$E/GhidraMn10300/data/languages
	rm -rf "$E/GhidraMn10300" "$E/GhidraMCP"
	mkdir -p "$L"
	: > "$E/GhidraMn10300/Module.manifest"
	sed "s/@extversion@/$(prop version)/" "$V/GhidraMn10300/extension.properties" > "$E/GhidraMn10300/extension.properties"
	cp "$V"/GhidraMn10300/data/languages/*.slaspec "$V"/GhidraMn10300/data/languages/*.sinc \
		"$V"/GhidraMn10300/data/languages/mn103.ldefs "$V"/GhidraMn10300/data/languages/mn103.pspec \
		"$V"/GhidraMn10300/data/languages/mn103.cspec tools/ghidra/mn103-olympus.cspec "$L"
	# upstream's call reloads the saved registers from the wrong end of the
	# frame; the Olympus cspec marks them unaffected instead
	patch -s -d "$E/GhidraMn10300" -p1 < tools/ghidra/mn103-call.patch
	sed -i 's|.*<compiler name="default".*|&\n\t\t<compiler name="Olympus" spec="mn103-olympus.cspec" id="olympus"/>|' "$L/mn103.ldefs"
	"$G/support/sleigh" "$L/mn103.slaspec" > /dev/null
	(cd "$V/ghidra-mcp" && ./gradlew -q --no-daemon buildExtension -PGHIDRA_INSTALL_DIR="$G" && uv sync -q --no-dev)
	unzip -q -o "$V"/ghidra-mcp/build/distributions/GhidraMCP-*.zip -d "$E"

	if [ -e "$P/em10.gpr" ]; then
		echo "ghidra/em10.gpr exists, left alone; remove ghidra/ to import again"
		return
	fi
	mkdir -p "$P"
	# seeds: everything fw.db has more than one garbage-prone call's word for
	sqlite3 disasm/fw.db "select printf('%x',addr) from func where ncallers!=1 or name is not null or nstr>0" > "$P/seeds.txt"
	sqlite3 -separator "$(printf '\t')" disasm/fw.db "select printf('%x',addr),coalesce(name,'') from func" > "$P/funcs.tsv"
	"$G/support/analyzeHeadless" "$P" em10 -import "unpacked/OLY_E_113_1400.dissected/$BIN" \
		-processor mn10300:LE:32:default -cspec olympus -loader BinaryLoader -loader-baseAddr 0x7D991020 \
		-scriptPath tools/ghidra -preScript ImportFw.java map "$P/seeds.txt" \
		-postScript ImportFw.java names "$P/funcs.tsv" tools/labels.tsv -log "$P/analysis.log"
}

serve() {
	# run_script_inline and run_ghidra_script: the server refuses them unless
	# this is set. It listens on the unix socket only, so they are reachable
	# by this user alone.
	export GHIDRA_MCP_ALLOW_SCRIPTS="${GHIDRA_MCP_ALLOW_SCRIPTS:-1}"
	exec "$G/support/launch.sh" fg jdk GhidraMCP "${GHIDRA_MCP_MAXMEM:-4G}" -Djava.awt.headless=true \
		com.xebyte.headless.GhidraMCPHeadlessServer --project "$P/em10.gpr" --program "$BIN"
}

stop() {
	[ -f "$P/server.pid" ] || return 0
	s=$(cat "$P/server.pid")
	if j=$(jvm); then
		curl -s -m 120 --unix-socket "$(sock "$j")" -X POST http://localhost/save_all_programs > /dev/null || true
	fi
	kill -- "-$s" 2> /dev/null || true
	i=0
	while [ $i -lt 100 ] && pgrep -s "$s" > /dev/null; do
		sleep 0.2
		i=$((i + 1))
	done
	rm -f "$P/server.pid"
}

# stdout belongs to the MCP client from here on
mcp() {
	if ! jvm > /dev/null; then
		setsid nohup "$0" serve > "$P/server.log" 2>&1 < /dev/null &
		echo $! > "$P/server.pid"
	fi
	# opening the project takes a few seconds; the bridge retries on its
	# own after that, so a slow start only delays the tool list
	i=0
	while [ $i -lt 40 ] && ! { j=$(jvm) && [ -S "$(sock "$j")" ]; }; do
		sleep 0.5
		i=$((i + 1))
	done
	exec "$V/ghidra-mcp/.venv/bin/bridge-mcp-ghidra" --transport stdio
}

decompile() {
	s=$PWD/tools/ghidra/DecompileAll.java
	o=$PWD/disasm/c
	if j=$(jvm) && [ -S "$(sock "$j")" ]; then
		curl -s -m 1800 --unix-socket "$(sock "$j")" -H 'Content-Type: application/json' \
			-d "{\"script_name\":\"$s\",\"args\":\"$o\",\"timeout_seconds\":1800}" \
			http://localhost/run_ghidra_script
		echo
	else
		"$G/support/analyzeHeadless" "$P" em10 -process "$BIN" -noanalysis -readOnly \
			-scriptPath tools/ghidra -postScript DecompileAll.java "$o" -log "$P/decompile.log"
	fi
}

case ${1:-} in
setup | serve | stop | mcp | decompile) "$1" ;;
gui) stop && exec "$G/ghidraRun" "$P/em10.gpr" ;;
*) sed -n '2,12s/^# \{0,1\}//p' "$0" >&2; exit 2 ;;
esac
