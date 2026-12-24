#!/usr/bin/env python3
"""Load tools/labels.tsv (addr<TAB>name) into the label table."""
import os, sqlite3
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
db = sqlite3.connect(ROOT + '/disasm/fw.db')
db.execute('create table if not exists label(addr integer primary key, name text)')
db.execute('delete from label')
for l in open(ROOT + '/tools/labels.tsv'):
    if l.strip() and not l.startswith('#'):
        a, n = l.split('\t')[:2]; db.execute('insert or replace into label values(?,?)', (int(a, 16), n.strip()))
db.commit()
