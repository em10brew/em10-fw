#!/bin/sh
# Annotate emulator call-trace lines with function names / first string from disasm/fw.db.
db="$(dirname "$0")/../disasm/fw.db"
while read -r cpu kw to rest; do
	n=$(sqlite3 "$db" "select coalesce(name,'') from func where addr=$((0x$to))" 2>/dev/null)
	[ -z "$n" ] && n=$(sqlite3 "$db" "select s from xref x join str s on s.addr=x.dst where x.src between $((0x$to)) and $((0x$to+400)) and x.kind!='call' order by x.src limit 1" 2>/dev/null | head -c 50)
	echo "$cpu $kw $to $rest  $n"
done
