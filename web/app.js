(() => {
'use strict';

const $ = (id) => document.getElementById(id);
const el = (tag, cls, text) => {
	const e = document.createElement(tag);
	if (cls) e.className = cls;
	if (text != null) e.textContent = text;
	return e;
};
const root = document.documentElement;

$('theme-toggle').onclick = () => {
	const light = root.dataset.theme
		? root.dataset.theme === 'light'
		: matchMedia('(prefers-color-scheme: light)').matches;
	const theme = light ? 'dark' : 'light';
	root.dataset.theme = theme;
	try {
		localStorage.setItem('theme', theme);
	} catch (e) {}
};

// The camera writes one line per entry: "dir,name,size,attributes,date,time",
// the last two FAT timestamps in its own local time.
const files = wlansd.map((line) => {
	const f = line.split(',');
	return { dir: f[0], name: f[1], size: f[2] >>> 0, folder: f[3] & 16, date: +f[4], time: +f[5] };
});
const two = (n) => (n < 10 ? '0' : '') + n;
const day = (d) => `${1980 + (d >> 9)}-${two((d >> 5) & 15)}-${two(d & 31)}`;
const clock = (t) => `${two(t >> 11)}:${two((t >> 5) & 63)}`;
const bytes = (n) => {
	let i = 0;
	while (n >= 1000 && i < 3) {
		n /= 1000;
		i++;
	}
	return (i && n < 10 ? n.toFixed(1) : Math.round(n)) + ' ' + ['B', 'kB', 'MB', 'GB'][i];
};
const plural = (n, word) => `${n} ${word}${n === 1 ? '' : 's'}`;

const here = decodeURI(location.pathname).replace(/\/+$/, '');
const parts = here.split('/').slice(1);
parts.forEach((p, i) => {
	const last = i === parts.length - 1;
	const c = el(last ? 'span' : 'a', '', p);
	if (last) c.setAttribute('aria-current', 'page');
	else c.href = '/' + parts.slice(0, i + 1).join('/');
	$('crumbs').append(i ? ' / ' : '', c);
});
document.title = 'em10 · ' + parts[parts.length - 1];

// ----------------------------------------------------------------- status

// Thumbnails in flight, and whether they wait for the viewer's picture.
let active = 0;
let hold = false;
let fails = 0;

function status() {
	const state = fails > 1 ? 'offline' : active || hold ? 'syncing' : 'synced';
	const text = { offline: 'no camera', syncing: 'loading', synced: 'ready' }[state];
	// The page's pill and the viewer's: the viewer covers the page.
	for (const pill of document.querySelectorAll('.sync')) {
		pill.dataset.state = state;
		if (pill.lastElementChild.textContent !== text) pill.lastElementChild.textContent = text;
	}
}

function empty(text) {
	$('empty').textContent = text;
	$('empty').hidden = false;
}

// ---------------------------------------------------------------- folders

function folders() {
	const dirs = files.filter((f) => f.folder).sort((a, b) => (a.name < b.name ? 1 : -1));
	// A card with one folder opens on it, unless that is where the visitor
	// just came back from.
	if (dirs.length === 1 && !document.referrer.startsWith(location.origin + here + '/')) {
		location.replace(here + '/' + dirs[0].name);
		return;
	}
	const list = el('ul', 'cards');
	for (const d of dirs) {
		const a = el('a', 'card');
		const body = el('span', 'card-body');
		a.href = d.dir + '/' + d.name;
		body.append(el('span', 'card-name', d.name), el('span', 'card-where', `${day(d.date)} ${clock(d.time)}`));
		a.append(body);
		const li = el('li');
		li.append(a);
		list.append(li);
	}
	$('shots').append(list);
	$('counts').textContent = plural(dirs.length, 'folder');
	if (!dirs.length) empty('no pictures on the card.');
	status();
}

// ------------------------------------------------------------------ shots

const KIND = { JPG: 'photo', JPEG: 'photo', MPO: 'photo', ORF: 'raw', MOV: 'video', AVI: 'video' };
const RANK = ['photo', 'raw', 'video', 'file'];
const LABEL = { all: 'all', photo: 'photos', raw: 'raw', video: 'video' };

const items = [];
const byStem = new Map();
let shown = [];
let filter = 'all';
let newest = true;

// The camera's HTTP server answers one request at a time, so thumbnails are
// asked for two at a time, nearest the viewport first, and stand aside while
// the viewer loads a picture.
const queue = [];
const io = new IntersectionObserver(
	(entries) => {
		for (const e of entries) {
			const it = e.target.item;
			const at = queue.indexOf(it);
			if (!e.isIntersecting) {
				if (at >= 0) queue.splice(at, 1);
			} else if (at < 0 && !it.busy) {
				queue.push(it);
			}
		}
		pump();
	},
	{ rootMargin: '300px 0px' },
);

const thumbUrl = (it) => '/get_thumbnail.cgi?DIR=' + it.main.url;
function pump() {
	while (!hold && active < 2 && queue.length) thumb(queue.shift());
	status();
}

const sideways = (turn) => turn === 6 || turn === 8;
const turn = (img, o) => {
	if (o === 3 || sideways(o)) img.dataset.turn = o;
	else delete img.dataset.turn;
};
let onthumb = () => {};

// Fetched rather than left to <img>, for two response headers: the picture's
// EXIF orientation (the thumbnail itself is never turned) and a movie's
// length in seconds.
function thumb(it) {
	const stop = new AbortController();
	const timer = setTimeout(() => stop.abort(), 15000);
	// An error status is still the camera answering: only silence counts
	// towards "no camera".
	let heard = false;
	active++;
	it.busy = true;
	fetch(thumbUrl(it), { signal: stop.signal })
		.then((r) => {
			heard = true;
			if (!r.ok) throw r.status;
			it.turn = +r.headers.get('X-Rotation-Info') || 1;
			const secs = +r.headers.get('X-Movie-Sec');
			if (secs && it.length) it.length.textContent += ` ${Math.floor(secs / 60)}:${two(secs % 60)}`;
			return r.blob();
		})
		.then(
			(blob) => {
				turn(it.img, it.turn);
				it.img.src = URL.createObjectURL(blob);
				return true;
			},
			() => false,
		)
		.then((ok) => {
			clearTimeout(timer);
			active--;
			it.busy = false;
			fails = heard ? 0 : fails + 1;
			if (ok || ++it.tries > 2) io.unobserve(it.tile);
			if (ok) onthumb(it);
			pump();
		});
}

// Coming back to the tab asks again for what failed while the camera slept.
const watch = () => {
	for (const it of shown) {
		if (it.thumb && !it.img.src && !it.busy) {
			io.unobserve(it.tile);
			io.observe(it.tile);
		}
	}
};
document.addEventListener('visibilitychange', () => {
	if (!document.hidden) watch();
});

function build() {
	for (const f of files) {
		if (f.folder) continue;
		const dot = f.name.lastIndexOf('.');
		const stem = dot < 0 ? f.name : f.name.slice(0, dot);
		f.ext = dot < 0 ? '' : f.name.slice(dot + 1).toUpperCase();
		f.kind = KIND[f.ext] || 'file';
		f.url = f.dir + '/' + f.name;
		let it = byStem.get(stem);
		if (!it) {
			// A picture and its raw file share a name and are one shot.
			it = { stem, files: [], kinds: {}, tries: 0 };
			byStem.set(stem, it);
			items.push(it);
		}
		it.files.push(f);
		it.kinds[f.kind] = true;
	}
	for (const it of items) {
		it.files.sort((a, b) => RANK.indexOf(a.kind) - RANK.indexOf(b.kind));
		const m = (it.main = it.files[0]);
		it.key = m.date * 65536 + m.time;
		it.thumb = m.kind !== 'file';

		const a = (it.tile = el('a', 'tile'));
		const pic = el('span', 'tile-pic');
		const foot = el('span', 'tile-foot');
		it.img = el('img', 'tile-thumb');
		it.img.alt = '';
		a.href = '#' + m.name;
		a.item = it;
		foot.append(el('span', 'tile-name', it.stem));
		for (const f of it.files) {
			if (f.kind === 'photo') continue;
			const badge = el('span', 'badge ' + f.kind, f.ext.toLowerCase() || 'file');
			if (f === m && f.kind === 'video') it.length = badge;
			foot.append(badge);
		}
		pic.dataset.ext = m.ext.toLowerCase();
		pic.append(it.img);
		a.append(pic, foot);
		it.li = el('li');
		it.li.append(a);
	}
}

function draw() {
	shown = items.filter((it) => filter === 'all' || it.kinds[filter]);
	shown.sort((a, b) => (a.key - b.key || (a.stem < b.stem ? -1 : 1)) * (newest ? -1 : 1));

	io.disconnect();
	queue.length = 0;
	const frag = document.createDocumentFragment();
	let label, grid, n;
	const close = () => label && label.append(` · ${n}`);
	for (const it of shown) {
		const d = day(it.main.date);
		if (!label || label.dataset.day !== d) {
			close();
			label = el('h2', 'section-label', d);
			label.dataset.day = d;
			grid = el('ul', 'grid');
			n = 0;
			frag.append(label, grid);
		}
		grid.append(it.li);
		n++;
	}
	close();
	$('shots').replaceChildren(frag);
	for (const it of shown) if (it.thumb && !it.img.src) io.observe(it.tile);

	for (const t of $('tabs').children) t.setAttribute('aria-selected', t.dataset.kind === filter);
	$('order').textContent = newest ? 'oldest first' : 'newest first';
	const size = items.reduce((sum, it) => sum + it.files.reduce((s, f) => s + f.size, 0), 0);
	$('counts').textContent =
		shown.length < items.length
			? `${shown.length} of ${plural(items.length, 'shot')}`
			: `${plural(items.length, 'shot')} · ${bytes(size)}`;
	status();
}

function shots() {
	build();
	if (!items.length) {
		empty('no pictures in this folder.');
		status();
		return;
	}
	// Tabs only where one of them would narrow the list.
	const count = (k) => items.filter((it) => k === 'all' || it.kinds[k]).length;
	if (['photo', 'raw', 'video'].some((k) => count(k) && count(k) < items.length)) {
		for (const k of Object.keys(LABEL)) {
			if (!count(k)) continue;
			const t = el('button', 'tab', `${LABEL[k]} ${count(k)}`);
			t.type = 'button';
			t.setAttribute('role', 'tab');
			t.dataset.kind = k;
			t.onclick = () => {
				filter = k;
				draw();
			};
			$('tabs').append(t);
		}
		$('tabs').hidden = false;
	}
	$('order').hidden = false;
	$('order').onclick = () => {
		newest = !newest;
		draw();
	};
	draw();
	viewer();
}

// ----------------------------------------------------------------- viewer

function viewer() {
	const dlg = $('viewer');
	const frame = $('v-frame');
	const small = $('v-thumb');
	const full = $('v-full');
	let cur = -1;
	// Whether this page put the viewer's history entry there, so closing can
	// step back over it instead of leaving it for the back button.
	let entered = false;

	// Longest edge the camera will scale a picture to; it offers these four.
	const want = Math.max(innerWidth, innerHeight) * Math.min(devicePixelRatio || 1, 2);
	const edge = [1024, 1600, 1920].find((s) => s >= want) || 2048;

	// The frame takes the picture's shape as it stands once turned upright.
	const shape = (img, o) => {
		const r = img.naturalWidth / img.naturalHeight;
		turn(img, o);
		if (r) frame.style.setProperty('--ar', sideways(o) ? 1 / r : r);
	};
	const sketch = (it) => {
		small.src = it.img.src;
		if (!full.dataset.on) shape(small, it.turn);
	};
	// With no picture to show, the thumbnail stays near its own size.
	const release = (ok, silent) => {
		hold = false;
		if (ok) fails = 0;
		else frame.dataset.small = 1;
		if (silent) fails += 2;
		pump();
	};

	// Scaled by the camera first; it only does that in play mode, so a refusal
	// switches it there and asks again; the last resort is the file itself.
	function load(it, attempt) {
		const m = it.main;
		const mine = () => dlg.open && shown[cur] === it;
		full.onload = () => {
			// A browser stands a picture up by its EXIF orientation; one that
			// still lies on its side came without and is turned here.
			const lying = sideways(it.turn) && full.naturalWidth > full.naturalHeight;
			shape(full, lying ? it.turn : 1);
			full.dataset.on = 1;
			release(true);
		};
		full.onerror = () => {
			if (!mine()) return;
			if (attempt === 0) {
				fetch('/switch_cammode.cgi?mode=play').then(
					() => mine() && load(it, 1),
					() => mine() && release(false, true),
				);
			} else if (attempt === 1 && m.kind === 'photo') {
				load(it, 2);
			} else {
				release(false);
			}
		};
		full.removeAttribute('src');
		full.src = attempt === 2 ? m.url : `/get_resizeimg.cgi?DIR=${m.url}&size=${edge}`;
	}

	function show(i) {
		const it = shown[i];
		const m = it.main;
		cur = i;
		$('v-name').textContent = it.stem;
		$('v-meta').textContent = `${day(m.date)} ${clock(m.time)} · ${i + 1} of ${shown.length}`;
		$('v-links').replaceChildren(
			...it.files.map((f) => {
				const a = el('a', 'glass-nav-link', `${f.ext.toLowerCase() || 'file'} ${bytes(f.size)}`);
				a.href = f.url;
				a.download = f.name;
				a.title = 'download ' + f.name;
				return a;
			}),
		);
		$('v-prev').disabled = !i;
		$('v-next').disabled = i === shown.length - 1;

		frame.style.removeProperty('--ar');
		delete full.dataset.on;
		full.removeAttribute('src');
		small.removeAttribute('src');
		if (it.img.src) {
			sketch(it);
		} else if (it.thumb && !it.busy) {
			const at = queue.indexOf(it);
			if (at >= 0) queue.splice(at, 1);
			thumb(it);
		}
		hold = m.kind === 'photo' || m.kind === 'raw';
		if (hold) {
			delete frame.dataset.small;
			load(it, 0);
		} else {
			frame.dataset.small = 1;
		}
		if (!dlg.open) dlg.showModal();
		status();
	}

	function shut() {
		entered = false;
		if (!dlg.open) return;
		dlg.close();
		full.removeAttribute('src');
		hold = false;
		const it = shown[cur];
		if (it) {
			it.tile.focus({ preventScroll: true });
			it.tile.scrollIntoView({ block: 'nearest' });
		}
		pump();
	}

	function route() {
		const it = byStem.get(location.hash.slice(1).replace(/\.[^.]*$/, ''));
		if (!it) return shut();
		if (!shown.includes(it)) {
			filter = 'all';
			draw();
		}
		show(shown.indexOf(it));
	}

	const leave = () => {
		if (entered) return history.back();
		history.replaceState(null, '', location.pathname);
		shut();
	};
	const step = (d) => {
		const it = shown[cur + d];
		if (it) location.replace('#' + it.main.name);
	};

	onthumb = (it) => dlg.open && shown[cur] === it && sketch(it);
	$('shots').addEventListener('click', (e) => {
		if (e.target.closest('.tile')) entered = true;
	});
	$('v-close').onclick = leave;
	$('v-prev').onclick = () => step(-1);
	$('v-next').onclick = () => step(1);
	$('v-stage').onclick = (e) => e.target === e.currentTarget && leave();
	dlg.addEventListener('cancel', (e) => {
		e.preventDefault();
		leave();
	});
	dlg.addEventListener('keydown', (e) => {
		if (e.key === 'ArrowLeft') step(-1);
		else if (e.key === 'ArrowRight') step(1);
	});

	let sx = null;
	let sy = 0;
	$('v-stage').addEventListener(
		'touchstart',
		(e) => {
			sx = e.touches.length === 1 ? e.touches[0].clientX : null;
			sy = e.touches[0].clientY;
		},
		{ passive: true },
	);
	$('v-stage').addEventListener(
		'touchend',
		(e) => {
			// A pinch-zoomed page pans with one finger; it must not turn the page.
			if (sx === null || (window.visualViewport && visualViewport.scale > 1.05)) return;
			const t = e.changedTouches[0];
			const dx = t.clientX - sx;
			const dy = t.clientY - sy;
			sx = null;
			if (Math.abs(dx) > 50 && Math.abs(dx) > 2 * Math.abs(dy)) step(dx < 0 ? 1 : -1);
		},
		{ passive: true },
	);

	addEventListener('hashchange', route);
	if (location.hash) route();
}

if (parts.length < 2) folders();
else shots();
})();
