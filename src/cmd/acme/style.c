#include <u.h>
#include <libc.h>
#include <draw.h>
#include <thread.h>
#include <cursor.h>
#include <mouse.h>
#include <keyboard.h>
#include <frame.h>
#include <fcall.h>
#include <plumb.h>
#include <libsec.h>
#include "dat.h"
#include "fns.h"

/* an image for each color used, kept for the life of the process */
typedef struct ColorEnt ColorEnt;
struct ColorEnt { ulong rgba; Image *img; };
static ColorEnt *imgcache;
static int nimgcache, mimgcache;

static Image*
colorimage(ulong rgba)
{
	int i;
	Image *img;
	for(i = 0; i < nimgcache; i++)
		if(imgcache[i].rgba == rgba)
			return imgcache[i].img;
	img = allocimage(display, Rect(0,0,1,1), screen->chan, 1, rgba);
	if(img == nil)
		return nil;
	if(nimgcache >= mimgcache){
		mimgcache = mimgcache ? mimgcache*2 : 32;
		imgcache  = erealloc(imgcache, mimgcache * sizeof(ColorEnt));
	}
	imgcache[nimgcache].rgba = rgba;
	imgcache[nimgcache].img  = img;
	nimgcache++;
	return img;
}

/* "#rrggbb" as opaque RGBA */
static int
parsecolor(char *s, ulong *out)
{
	ulong v;
	char *ep;
	if(*s != '#')
		return 0;
	v = strtoul(s+1, &ep, 16);
	if(ep == s+1 || ep-(s+1) != 6)
		return 0;
	*out = (v << 8) | 0xFF;
	return 1;
}

static void
parseproperty(Style *e, char *tok)
{
	ulong v;
	if(strncmp(tok, "fg=", 3) == 0 && parsecolor(tok+3, &v))
		e->fg = v;
	else if(strncmp(tok, "bg=", 3) == 0 && parsecolor(tok+3, &v))
		e->bg = v;
}

static void
freestyle(Style *e)
{
	free(e->name);
	e->name = nil;
}

void
winclearstyle(Window *w)
{
	int i;
	for(i = 0; i < w->npal; i++)
		freestyle(&w->pal[i]);
	free(w->pal);
	w->pal  = nil;
	w->npal = 0;
	free(w->span);
	w->span  = nil;
	w->nspan = 0;
}

static int
findstyle(Style *pal, int npal, char *name)
{
	int i;
	for(i = 0; i < npal; i++)
		if(pal[i].name != nil && strcmp(pal[i].name, name) == 0)
			return i;
	return -1;
}

/* an entry's colors, else base's, else the frame's */
static void
resolvecolors(Window *w, int p, Frame *f, Image **back, Image **text)
{
	Style *e    = &w->pal[p];
	Style *base = &w->pal[0];

	if(e->bg != Nocolor)
		*back = colorimage(e->bg);
	else if(p > 0 && base->bg != Nocolor)
		*back = colorimage(base->bg);
	else
		*back = f->cols[BACK];
	if(*back == nil)
		*back = f->cols[BACK];

	if(e->fg != Nocolor)
		*text = colorimage(e->fg);
	else if(p > 0 && base->fg != Nocolor)
		*text = colorimage(base->fg);
	else
		*text = f->cols[TEXT];
	if(*text == nil)
		*text = f->cols[TEXT];
}

/* give the frame the window's palette and its spans in view, and redraw */
void
winframesync(Window *w)
{
	Frame *f;
	Text *t;
	Image **pal;
	Frspan *fs;
	ulong org, n;
	int nfs, i;
	ulong k;

	t   = &w->body;
	f   = &t->fr;
	org = (ulong)t->org;
	n   = (ulong)f->nchars;

	if(w->npal == 0){
		frsetstyle(f, 0, nil, 0, nil);
		frredraw(f);
		flushimage(display, 1);
		return;
	}

	/* a selection keeps its text color, on the usual highlight */
	pal = emalloc(w->npal * NCOL * sizeof(Image*));
	for(i = 0; i < w->npal; i++){
		Image *back, *text;
		resolvecolors(w, i, f, &back, &text);
		pal[i*NCOL + BACK]  = back;
		pal[i*NCOL + HIGH]  = f->cols[HIGH];
		pal[i*NCOL + BORD]  = f->cols[BORD];
		pal[i*NCOL + TEXT]  = text;
		pal[i*NCOL + HTEXT] = text;
	}

	if(n == 0 || w->nspan == 0){
		frsetstyle(f, w->npal, pal, 0, nil);
		free(pal);
		frredraw(f);
		flushimage(display, 1);
		return;
	}

	/* each character in view gets its entry; runs of one become spans */
	int *c = emalloc(n * sizeof(int));
	memset(c, 0, n * sizeof(int));
	for(i = 0; i < w->nspan; i++){
		Span *s = &w->span[i];
		ulong s0   = s->start;
		ulong s1   = s->start + s->len;
		ulong from = s0 < org   ? org   : s0;
		ulong to   = s1 > org+n ? org+n : s1;
		if(from < to)
			for(k = from-org; k < to-org; k++)
				c[k] = s->pal;
		if(s0 > org+n)
			break;
	}
	fs  = emalloc(n * sizeof(Frspan));
	nfs = 0;
	fs[0].pal = c[0];
	fs[0].nrune = 1;
	for(k = 1; k < n; k++){
		if(c[k] == fs[nfs].pal){
			fs[nfs].nrune++;
			continue;
		}
		nfs++;
		fs[nfs].pal = c[k];
		fs[nfs].nrune = 1;
	}
	nfs++;
	free(c);

	frsetstyle(f, w->npal, pal, nfs, fs);
	free(pal);
	free(fs);
	frredraw(f);
	flushimage(display, 1);
}

/* text inserted inside a span splits it, and is base */
void
winstyleinsert(Window *w, uint q0, uint n)
{
	int i;
	Span *s;

	if(n == 0 || w->nspan == 0)
		return;

	for(i = 0; i < w->nspan; i++){
		s = &w->span[i];
		if((ulong)q0 < s->start){
			s->start += n;
		} else if((ulong)q0 < s->start + s->len){
			ulong left  = (ulong)q0 - s->start;
			ulong right = s->len - left;
			int   p     = s->pal;
			if(left == 0){
				s->start += n;
			} else {
				s->len = left;
				w->span = erealloc(w->span, (w->nspan+1)*sizeof(Span));
				memmove(&w->span[i+2], &w->span[i+1],
				        (w->nspan-i-1)*sizeof(Span));
				w->span[i+1].start = (ulong)q0 + n;
				w->span[i+1].len   = right;
				w->span[i+1].pal   = p;
				w->nspan++;
				i++;
			}
		}
	}
}

void
winstyledelete(Window *w, uint q0, uint q1)
{
	Span *out;
	int nout, i;
	ulong del, dq0, dq1;

	if(q0 >= q1 || w->nspan == 0)
		return;

	del = (ulong)(q1 - q0);
	dq0 = (ulong)q0;
	dq1 = (ulong)q1;
	out  = emalloc(w->nspan * 2 * sizeof(Span));
	nout = 0;

	for(i = 0; i < w->nspan; i++){
		Span *s = &w->span[i];
		ulong s0 = s->start, s1 = s->start + s->len;

		if(s1 <= dq0){
			out[nout++] = *s;
		} else if(s0 >= dq1){
			out[nout]        = *s;
			out[nout].start -= del;
			nout++;
		} else {
			if(s0 < dq0){
				out[nout].start = s0;
				out[nout].len   = dq0 - s0;
				out[nout].pal   = s->pal;
				nout++;
			}
			if(s1 > dq1){
				ulong b = dq1 < s0 ? s0 : dq1;
				out[nout].start = b - del;
				out[nout].len   = s1 - b;
				out[nout].pal   = s->pal;
				nout++;
			}
		}
	}
	free(w->span);
	w->span  = out;
	w->nspan = nout;
}

char*
winstyleprint(Window *w)
{
	char *out;
	int nout, mout, n, i;
	char line[512];
	Style *e;

	mout = 256;
	out  = emalloc(mout);
	nout = 0;

	for(i = 0; i < w->npal; i++){
		e = &w->pal[i];
		if(e->name == nil)
			continue;
		n = snprint(line, sizeof line, ":%s", e->name);
		if(e->fg != Nocolor)
			n += snprint(line+n, sizeof line - n,
			             " fg=#%06lux", (e->fg >> 8) & 0xFFFFFFUL);
		if(e->bg != Nocolor)
			n += snprint(line+n, sizeof line - n,
			             " bg=#%06lux", (e->bg >> 8) & 0xFFFFFFUL);
		line[n++] = '\n';
		while(nout + n + 1 > mout){ mout *= 2; out = erealloc(out, mout); }
		memmove(out + nout, line, n);
		nout += n;
	}

	for(i = 0; i < w->nspan; i++){
		Span *s = &w->span[i];
		char *name = "base";
		if(s->pal >= 0 && s->pal < w->npal
		   && w->pal[s->pal].name != nil)
			name = w->pal[s->pal].name;
		n = snprint(line, sizeof line, "%lud %lud %s\n", s->start, s->len, name);
		while(nout + n + 1 > mout){ mout *= 2; out = erealloc(out, mout); }
		memmove(out + nout, line, n);
		nout += n;
	}

	out[nout] = '\0';
	return out;
}

/* a span as parsed, before its name is looked up */
typedef struct Rawspan Rawspan;
struct Rawspan {
	ulong  start;
	ulong  len;
	char  *name;
};

/*
 * Without an address, buf replaces the palette and spans.  With one, its
 * entries replace those of the same name, and its spans, counted from
 * addr.q0, replace those in addr.
 */
void
winparsestyle(Window *w, char *buf, int nbuf, int hasaddr, Range addr)
{
	char *p, *e, *nl, *lend;
	int i, j;

	Style *newpal  = nil;
	int            newpalcap = 0, nnewpal = 0;

	Rawspan *raw  = nil;
	int     mraw = 0, nraw = 0;

	p = buf;
	e = buf + nbuf;
	while(p < e){
		nl   = memchr(p, '\n', e - p);
		lend = nl ? nl : e;

		while(p < lend && (*p == ' ' || *p == '\t'))
			p++;
		if(p >= lend || *p == '#'){
			p = nl ? nl+1 : e;
			continue;
		}

		if(*p == ':'){
			/* :name [fg=#rrggbb] [bg=#rrggbb] */
			p++;
			char *ns = p;
			while(p < lend && *p != ' ' && *p != '\t')
				p++;
			if(p == ns){ p = nl ? nl+1 : e; continue; }
			char savec = *p; *p = '\0';
			char *palname = estrdup(ns);
			*p = savec;

			if(nnewpal >= newpalcap){
				newpalcap = newpalcap ? newpalcap*2 : 8;
				newpal = erealloc(newpal, newpalcap * sizeof(Style));
			}
			Style *ne = &newpal[nnewpal++];
			memset(ne, 0, sizeof *ne);
			ne->name = palname;

			while(p < lend){
				while(p < lend && (*p == ' ' || *p == '\t'))
					p++;
				if(p >= lend) break;
				char *ts = p;
				while(p < lend && *p != ' ' && *p != '\t')
					p++;
				char save2 = *p; *p = '\0';
				parseproperty(ne, ts);
				*p = save2;
			}
		} else {
			/* start length name */
			char *ep;
			ulong start = strtoul(p, &ep, 10);
			if(ep == p){ p = nl ? nl+1 : e; continue; }
			p = ep;
			while(p < lend && (*p == ' ' || *p == '\t')) p++;
			ulong len = strtoul(p, &ep, 10);
			if(ep == p){ p = nl ? nl+1 : e; continue; }
			p = ep;
			while(p < lend && (*p == ' ' || *p == '\t')) p++;

			char *ns = p;
			while(p < lend && *p != ' ' && *p != '\t')
				p++;
			if(p == ns){ p = nl ? nl+1 : e; continue; }
			char save3 = *p; *p = '\0';
			char *rname = estrdup(ns);
			*p = save3;

			if(len > 0){
				if(nraw >= mraw){
					mraw = mraw ? mraw*2 : 32;
					raw = erealloc(raw, mraw * sizeof(Rawspan));
				}
				raw[nraw].start = start;
				raw[nraw].len   = len;
				raw[nraw].name  = rname;
				nraw++;
			} else {
				free(rname);
			}
		}
		p = nl ? nl+1 : e;
	}

	if(!hasaddr){
		winclearstyle(w);
		w->pal  = newpal;
		w->npal = nnewpal;
		newpal  = nil;
		nnewpal = 0;
	} else {
		for(i = 0; i < nnewpal; i++){
			int k = findstyle(w->pal, w->npal, newpal[i].name);
			if(k >= 0){
				freestyle(&w->pal[k]);
				w->pal[k] = newpal[i];
			} else {
				w->pal = erealloc(w->pal,
				    (w->npal+1)*sizeof(Style));
				w->pal[w->npal++] = newpal[i];
			}
			newpal[i].name = nil;
		}
		free(newpal);
		newpal = nil;
	}

	/* base comes first, as frsetstyle takes the frame's colors from it */
	if(w->npal > 0){
		int b = findstyle(w->pal, w->npal, "base");
		if(b < 0){
			w->pal = erealloc(w->pal,
			    (w->npal+1)*sizeof(Style));
			memmove(&w->pal[1], &w->pal[0],
			    w->npal*sizeof(Style));
			memset(&w->pal[0], 0, sizeof(Style));
			w->pal[0].name = estrdup("base");
			w->npal++;
			for(j = 0; j < w->nspan; j++)
				w->span[j].pal++;
		} else if(b > 0){
			Style tmp = w->pal[0];
			w->pal[0] = w->pal[b];
			w->pal[b] = tmp;
			for(j = 0; j < w->nspan; j++){
				if(w->span[j].pal == 0)
					w->span[j].pal = b;
				else if(w->span[j].pal == b)
					w->span[j].pal = 0;
			}
		}
	}

	Span *newspan  = nil;
	int   nnewspan = 0;
	if(nraw > 0){
		newspan = emalloc(nraw * sizeof(Span));
		for(i = 0; i < nraw; i++){
			ulong q = raw[i].start;
			if(hasaddr)
				q += (ulong)addr.q0;
			int k = findstyle(w->pal, w->npal, raw[i].name);
			if(k < 0)
				k = 0;
			newspan[nnewspan].start = q;
			newspan[nnewspan].len   = raw[i].len;
			newspan[nnewspan].pal   = k;
			nnewspan++;
		}
	}
	for(i = 0; i < nraw; i++)
		free(raw[i].name);
	free(raw);

	if(!hasaddr){
		w->span  = newspan;
		w->nspan = nnewspan;
	} else {
		ulong q0 = (ulong)addr.q0, q1 = (ulong)addr.q1;
		int   mout = w->nspan * 2 + nnewspan + 4;
		Span *out = emalloc(mout * sizeof(Span));
		int nout = 0;

		for(i = 0; i < w->nspan; i++){
			Span *s = &w->span[i];
			ulong s0 = s->start, s1 = s->start + s->len;
			if(s0 < q0){
				ulong end = s1 < q0 ? s1 : q0;
				if(end > s0){
					out[nout].start = s0;
					out[nout].len   = end - s0;
					out[nout].pal   = s->pal;
					nout++;
				}
			}
			if(s1 > q1){
				ulong b = s0 > q1 ? s0 : q1;
				if(s1 > b){
					out[nout].start = b;
					out[nout].len   = s1 - b;
					out[nout].pal   = s->pal;
					nout++;
				}
			}
		}
		for(i = 0; i < nnewspan; i++)
			out[nout++] = newspan[i];
		free(newspan);

		/* by start; nearly sorted already */
		for(i = 1; i < nout; i++){
			Span key = out[i];
			j = i - 1;
			while(j >= 0 && out[j].start > key.start){
				out[j+1] = out[j];
				j--;
			}
			out[j+1] = key;
		}

		free(w->span);
		w->span  = out;
		w->nspan = nout;
	}
}

/* called with w locked, as a written style file is closed */
void
xfidstyleflush(Window *w, char *buf, int nbuf, int hasaddr, Range addr)
{
	if(buf == nil || nbuf == 0){
		if(!hasaddr){
			winclearstyle(w);
			winframesync(w);
		}
		return;
	}
	winparsestyle(w, buf, nbuf, hasaddr, addr);
	winframesync(w);
}
