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
typedef struct Colorimage Colorimage;
struct Colorimage
{
	ulong	rgba;
	Image	*i;
};
static Colorimage *colorimages;
static int ncolorimages;

static Image*
colorimage(ulong rgba)
{
	Colorimage *c;
	Image *i;

	for(c = colorimages; c < colorimages+ncolorimages; c++)
		if(c->rgba == rgba)
			return c->i;
	i = allocimage(display, Rect(0,0,1,1), screen->chan, 1, rgba);
	if(i == nil)
		return nil;
	colorimages = erealloc(colorimages, (ncolorimages+1)*sizeof colorimages[0]);
	c = &colorimages[ncolorimages++];
	c->rgba = rgba;
	c->i = i;
	return i;
}

/* buf as a string, to be cut into lines in place */
static char*
bufstr(char *buf, int nbuf)
{
	char *s;

	s = emalloc(nbuf+1);
	memmove(s, buf, nbuf);
	s[nbuf] = '\0';
	return s;
}

/* "rrggbb", opaque, or "rrggbbaa", with or without a leading #, as RGBA */
static int
parsecolor(char *s, ulong *out)
{
	ulong v;
	int n;

	if(*s == '#')
		s++;
	n = strspn(s, "0123456789abcdefABCDEF");
	if(s[n] != '\0' || (n != 6 && n != 8))
		return 0;
	v = strtoul(s, nil, 16);
	*out = n == 6 ? (v<<8) | 0xFF : v;
	return 1;
}

/* c laid over the opaque b; c alone where it is opaque or b is unset */
static ulong
over(ulong c, ulong b)
{
	ulong a, r;
	int s;

	if(c == Nocolor)
		return b;
	a = c & 0xFF;
	if(a == 0xFF || b == Nocolor)
		return c | 0xFF;
	r = 0xFF;
	for(s = 8; s < 32; s += 8)
		r |= ((((c>>s)&0xFF)*a + ((b>>s)&0xFF)*(0xFF-a) + 0x7F)/0xFF) << s;
	return r;
}

static int
isname(char *name, char **names, int n)
{
	int i;

	for(i = 0; i < n; i++)
		if(strcmp(name, names[i]) == 0)
			return 1;
	return 0;
}

/* names whose bare color is their background, as theme(7) has it */
static char *backnames[] = { "tag", "tagsel1", "body", "bodysel1" };

/* names with one color, given bare */
static char *onenames[] = {
	"tagbord", "bodybord", "dirty", "button", "trough", "thumb",
	"tagsel2", "tagsel3", "bodysel2", "bodysel3",
};

/* "name [fg=color] [bg=color] [color]", a line of theme(7) */
static int
parseentry(char *line, Style *s)
{
	char *name, *f[16];
	int i, n, one;
	ulong v;

	n = tokenize(line, f, nelem(f));
	if(n == 0)
		return 0;
	name = f[0];
	if(*name == ':')
		name++;
	if(!isalpha((uchar)*name))
		return 0;
	memset(s, 0, sizeof *s);
	s->name = estrdup(name);
	one = isname(name, onenames, nelem(onenames));
	for(i = 1; i < n; i++){
		if(!one && strncmp(f[i], "fg=", 3) == 0 && parsecolor(f[i]+3, &v))
			s->fg = v;
		else if(!one && strncmp(f[i], "bg=", 3) == 0 && parsecolor(f[i]+3, &v))
			s->bg = v;
		else if(parsecolor(f[i], &v)){
			if(isname(name, backnames, nelem(backnames)))
				s->bg = v;
			else
				s->fg = v;
		}
	}
	return 1;
}

static void
freestyle(Style *e)
{
	free(e->name);
	e->name = nil;
}

static void
freestyles(Style **pal, int *npal)
{
	int i;

	for(i = 0; i < *npal; i++)
		freestyle(&(*pal)[i]);
	free(*pal);
	*pal = nil;
	*npal = 0;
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

/* e in place of pal's entry of its name, else after them; a later line wins */
static void
addstyle(Style **pal, int *npal, Style e)
{
	int k;

	if((k = findstyle(*pal, *npal, e.name)) >= 0){
		freestyle(&(*pal)[k]);
		(*pal)[k] = e;
		return;
	}
	*pal = erealloc(*pal, (*npal+1)*sizeof(Style));
	(*pal)[(*npal)++] = e;
}

/* buf's lines, a styles file, in place of pal */
static void
parsestyles(char *buf, int nbuf, Style **pal, int *npal)
{
	char *s, *p, *nl;
	Style e;

	freestyles(pal, npal);
	s = bufstr(buf, nbuf);
	for(p = s; p != nil; p = nl){
		if((nl = strchr(p, '\n')) != nil)
			*nl++ = '\0';
		if(parseentry(p, &e))
			addstyle(pal, npal, e);
	}
	free(s);
}

/* the spans go; the window's styles stay */
void
winclearspans(Window *w)
{
	free(w->span);
	w->span = nil;
	w->nspan = 0;
}

void
winclearstyle(Window *w)
{
	freestyles(&w->pal, &w->npal);
	freestyles(&w->styles, &w->nstyles);
	winclearspans(w);
}

/* the root's styles file, the theme every window takes */
static Style *theme;
static int ntheme;

/* names whose colors stack, each level's over the one beneath */
static char *stacknames[] = { "tag", "body" };

/* acme's own colors, under the theme */
static Style defstyle[] = {
	{ "tag",	DBlack,	Nocolor },	/* bg mixed in themecols */
	{ "tagsel1",	Nocolor,	DPalegreygreen },
	{ "tagbord",	DPurpleblue,	Nocolor },
	{ "body",	DBlack,	Nocolor },
	{ "bodysel1",	Nocolor,	DDarkyellow },
	{ "bodybord",	DYellowgreen,	Nocolor },
	{ "dirty",	DMedblue,	Nocolor },
	{ "button",	DPurpleblue,	Nocolor },
	{ "tagsel2",	0xAA0000FF,	Nocolor },
	{ "tagsel3",	0x006600FF,	Nocolor },
	{ "bodysel2",	0xAA0000FF,	Nocolor },
	{ "bodysel3",	0x006600FF,	Nocolor },
};

/* a quarter of c1 over c3, as allocimagemix draws it */
static ulong
mix(ulong c1, ulong c3)
{
	ulong v;
	int s;

	v = 0xFF;
	for(s = 8; s < 32; s += 8)
		v |= ((((c1>>s)&0xFF)*0x3F + ((c3>>s)&0xFF)*0xC0)/0xFF) << s;
	return v;
}

/* where a name's colors come from: acme, under the theme, under the window */
enum { Lacme, Ltheme, Lwin };

/* name's entry at level l, if it gives a color */
static Style*
layer(Window *w, int l, char *name)
{
	Style *p;
	int n, k;

	switch(l){
	case Lwin:
		if(w == nil)
			return nil;
		p = w->styles;
		n = w->nstyles;
		break;
	case Ltheme:
		p = theme;
		n = ntheme;
		break;
	default:
		p = defstyle;
		n = nelem(defstyle);
		break;
	}
	k = findstyle(p, n, name);
	if(k < 0 || (p[k].fg == Nocolor && p[k].bg == Nocolor))
		return nil;
	return &p[k];
}

/*
 * The colors of name from level l down: those of the highest entry that
 * gives one.  Where it leaves one out, a stacked name (tag, body) takes the
 * levels beneath, and any other the context fg and bg.  A translucent
 * background is laid over what it would otherwise be.  The text color
 * keeps its alpha, to be laid over the background last.
 */
static void
resolve(Window *w, int l, char *name, int stack, ulong fg, ulong bg, ulong *rfg, ulong *rbg)
{
	Style *e;
	ulong ufg, ubg;

	e = nil;
	for(; l >= Lacme; l--)
		if((e = layer(w, l, name)) != nil)
			break;
	if(e == nil){
		*rfg = fg;
		*rbg = bg;
		return;
	}
	ufg = fg;
	ubg = bg;
	if(stack && l > Lacme)
		resolve(w, l-1, name, stack, fg, bg, &ufg, &ubg);
	*rfg = e->fg != Nocolor ? e->fg : ufg;
	*rbg = e->bg != Nocolor ? over(e->bg, ubg) : ubg;
}

static void
setcol(Image **i, ulong v)
{
	Image *m;

	if(v != Nocolor && (m = colorimage(v)) != nil)
		*i = m;
}

/* whether w's styles or the theme give name a color */
int
styleset(Window *w, char *name)
{
	return layer(w, Lwin, name) != nil || layer(w, Ltheme, name) != nil;
}

/* name's one color in w, over the background of under, tag or body */
Image*
stylecolor(Window *w, char *name, char *under)
{
	ulong fg, bg, c, ubg;
	Image *i;

	resolve(w, Lwin, under, 1, Nocolor, Nocolor, &fg, &ubg);
	resolve(w, Lwin, name, 0, Nocolor, Nocolor, &c, &bg);
	i = display->black;
	setcol(&i, over(c, ubg));
	return i;
}

/* the frame colors of name, sel and bord: the selection and border over name's */
static void
setcols(Image **cols, Window *w, char *name, char *sel, char *bord)
{
	ulong fg, back, text, high, b;

	resolve(w, Lwin, name, 1, Nocolor, Nocolor, &fg, &back);
	text = over(fg, back);
	setcol(&cols[BACK], back);
	setcol(&cols[TEXT], text);
	resolve(w, Lwin, sel, 0, text, back, &fg, &high);
	setcol(&cols[HIGH], high);
	setcol(&cols[HTEXT], over(fg, high));
	resolve(w, Lwin, bord, 0, Nocolor, Nocolor, &b, &fg);
	setcol(&cols[BORD], over(b, back));
}

/* tagcols and textcols under the theme */
void
themecols(void)
{
	defstyle[findstyle(defstyle, nelem(defstyle), "tag")].bg = mix(DPalebluegreen, DWhite);
	defstyle[findstyle(defstyle, nelem(defstyle), "body")].bg = mix(DPaleyellow, DWhite);
	setcols(tagcols, nil, "tag", "tagsel1", "tagbord");
	setcols(textcols, nil, "body", "bodysel1", "bodybord");
}

/* the colors of w's tag and body, from its styles and the theme */
void
winsetcols(Window *w)
{
	setcols(w->tag.fr.cols, w, "tag", "tagsel1", "tagbord");
	setcols(w->cols, w, "body", "bodysel1", "bodybord");
	memmove(w->body.fr.cols, w->cols, sizeof w->cols);
}

/* repaint w in place after a change to its styles or the theme */
void
winrecolor(Window *w)
{
	Column *c;
	Rectangle r;
	int y;

	c = w->col;
	if(c == nil)
		return;
	winsetcols(w);
	frinittick(&w->tag.fr);
	frinittick(&w->body.fr);
	textresize(&w->tag, w->tag.all, TRUE);
	windrawbutton(w);
	/* as winresize lays it out: the rule under the tag, then the body */
	r = w->body.all;
	y = r.min.y;
	if(y+1+w->body.fr.font->height > r.max.y){
		/* no room for the body: the last window's color runs to the column's foot */
		if(c->w[c->nw-1] == w)
			r.max.y = c->r.max.y;
		draw(screen, r, w->body.fr.cols[BACK], nil, ZP);
		return;
	}
	draw(screen, Rect(r.min.x, y, r.max.x, y+1), w->tag.fr.cols[BORD], nil, ZP);
	r.min.y = y+1;
	textresize(&w->body, r, TRUE);
	w->body.all.min.y = y;
	textscrdraw(&w->body);
}

/* the opaque colors of text named name: its style's, laid over the body's */
static void
shown(Window *w, char *name, ulong *fg, ulong *bg)
{
	ulong bfg, bbg;

	resolve(w, Lwin, "body", 1, Nocolor, Nocolor, &bfg, &bbg);
	if(strcmp(name, "body") == 0){
		*fg = bfg;
		*bg = bbg;
	}else
		resolve(w, Lwin, name, 0, bfg, bbg, fg, bg);
	*fg = over(*fg, *bg);
}

/* the runs of each palette entry in the frame's view, nil if none */
static Frspan*
viewspans(Window *w, int *nfs)
{
	Frspan *fs;
	Span *s;
	ulong org, n, k, from, to;
	int *c;

	*nfs = 0;
	org = w->body.org;
	n = w->body.fr.nchars;
	if(n == 0 || w->nspan == 0)
		return nil;
	c = emalloc(n*sizeof c[0]);
	for(s = w->span; s < w->span+w->nspan && s->start < org+n; s++){
		from = s->start < org ? org : s->start;
		to = s->start+s->len > org+n ? org+n : s->start+s->len;
		for(k = from; k < to; k++)
			c[k-org] = s->pal;
	}
	fs = emalloc(n*sizeof fs[0]);
	for(k = 0; k < n; k++){
		if(*nfs > 0 && fs[*nfs-1].pal == c[k])
			fs[*nfs-1].nrune++;
		else{
			fs[*nfs].pal = c[k];
			fs[(*nfs)++].nrune = 1;
		}
	}
	free(c);
	return fs;
}

/* give the frame the window's palette and its spans in view, and redraw */
void
winframesync(Window *w)
{
	Image **pal;
	Frspan *fs;
	ulong fg, bg;
	int np, nfs, i;

	/* text in the body's color selects as the body's; other text keeps its color */
	np = w->npal > 0 ? w->npal : 1;
	pal = emalloc(np*NCOL*sizeof pal[0]);
	for(i = 0; i < np; i++){
		memmove(&pal[i*NCOL], w->cols, NCOL*sizeof pal[0]);
		shown(w, i < w->npal ? w->pal[i].name : "body", &fg, &bg);
		setcol(&pal[i*NCOL + BACK], bg);
		setcol(&pal[i*NCOL + TEXT], fg);
		if(pal[i*NCOL + TEXT] != w->cols[TEXT])
			pal[i*NCOL + HTEXT] = pal[i*NCOL + TEXT];
	}
	fs = viewspans(w, &nfs);
	frsetstyle(&w->body.fr, np, pal, nfs, fs);
	free(pal);
	free(fs);
	frredraw(&w->body.fr);
	flushimage(display, 1);
}

static void	sortspans(Span*, int);

/* text inserted inside a span splits it, and is unstyled */
void
winspansinsert(Window *w, uint q0, uint n)
{
	Span *s;
	int i, split;

	if(n == 0)
		return;
	split = 0;
	for(i = 0; i < w->nspan; i++){
		s = &w->span[i];
		if(q0 <= s->start)
			s->start += n;
		else if(q0 < s->start+s->len){
			w->span = erealloc(w->span, (w->nspan+1)*sizeof(Span));
			s = &w->span[i];
			memmove(s+2, s+1, (w->nspan-i-1)*sizeof(Span));
			s[1] = s[0];
			s[1].start = q0+n;
			s[1].len = s->start+s->len-q0;
			s->len = q0-s->start;
			w->nspan++;
			i++;
			split = 1;
		}
	}
	/* a split's tail may start after spans that overlap its head */
	if(split)
		sortspans(w->span, w->nspan);
}

/* what is left of a span cut by a deletion closes up */
void
winspansdelete(Window *w, uint q0, uint q1)
{
	Span s;
	ulong e;
	int i, n;

	if(q0 >= q1)
		return;
	n = 0;
	for(i = 0; i < w->nspan; i++){
		s = w->span[i];
		e = s.start+s.len;
		if(s.start >= q1)
			s.start -= q1-q0;
		else if(e > q0){
			s.len = 0;
			if(s.start < q0)
				s.len = q0-s.start;
			else
				s.start = q0;
			if(e > q1)
				s.len += e-q1;
		}
		if(s.len > 0)
			w->span[n++] = s;
	}
	w->nspan = n;
}

/* c as rrggbb, or rrggbbaa if translucent, after sep and k */
static void
fmtcolor(Fmt *f, char **sep, char *k, ulong c)
{
	if((c & 0xFF) == 0xFF)
		fmtprint(f, "%s%s%06lux", *sep, k, c>>8);
	else
		fmtprint(f, "%s%s%08lux", *sep, k, c);
	*sep = " ";
}

/* e as a line of theme(7) */
static void
fmtstyle(Fmt *f, Style *e)
{
	char *sep;

	sep = "\t";
	fmtprint(f, "%s", e->name);
	if(isname(e->name, onenames, nelem(onenames))){
		if(e->fg != Nocolor)
			fmtcolor(f, &sep, "", e->fg);
	}else{
		if(e->fg != Nocolor)
			fmtcolor(f, &sep, "fg=", e->fg);
		if(e->bg != Nocolor)
			fmtcolor(f, &sep, "bg=", e->bg);
	}
	fmtprint(f, "\n");
}

char*
winspansprint(Window *w)
{
	Fmt f;
	Span *s;

	fmtstrinit(&f);
	for(s = w->span; s < w->span+w->nspan; s++)
		fmtprint(&f, "%lud %lud %s\n", s->start, s->len, w->pal[s->pal].name);
	return fmtstrflush(&f);
}

char*
winstylesprint(Window *w)
{
	Fmt f;
	int i;

	fmtstrinit(&f);
	for(i = 0; i < w->nstyles; i++)
		fmtstyle(&f, &w->styles[i]);
	return fmtstrflush(&f);
}

/* name's entry in the names spans use; body, the unstyled text, is the first */
static int
spanname(Window *w, char *name)
{
	Style e;
	int k;

	if(w->npal == 0){
		memset(&e, 0, sizeof e);
		e.name = estrdup("body");
		addstyle(&w->pal, &w->npal, e);
	}
	if((k = findstyle(w->pal, w->npal, name)) >= 0)
		return k;
	memset(&e, 0, sizeof e);
	e.name = estrdup(name);
	addstyle(&w->pal, &w->npal, e);
	return w->npal-1;
}

/* s sorted by start; of those that start together, a later one stays later */
static void
sortspans(Span *s, int n)
{
	Span t;
	int i, j;

	for(i = 1; i < n; i++){
		t = s[i];
		for(j = i; j > 0 && s[j-1].start > t.start; j--)
			s[j] = s[j-1];
		s[j] = t;
	}
}

/*
 * buf's lines, each "start length name", in runes.  Without an address
 * they replace the window's spans; with one, they count from addr.q0 and
 * replace those in addr.
 */
static void
parsespans(Window *w, char *buf, int nbuf, int hasaddr, Range addr)
{
	char *s, *p, *nl, *f[3];
	Span *out, *o;
	int n;
	ulong q0, q1, start, len, e;

	q0 = 0;
	q1 = w->body.file->b.nc;
	if(hasaddr){
		q0 = addr.q0;
		if(addr.q1 < q1)
			q1 = addr.q1;
		if(q1 < q0)
			q1 = q0;
	}
	s = bufstr(buf, nbuf);
	n = 2*w->nspan + 1;
	for(p = s; (p = strchr(p, '\n')) != nil; p++)
		n++;
	out = emalloc(n*sizeof(Span));
	n = 0;

	/* with an address, the spans outside it stay */
	if(hasaddr)
		for(o = w->span; o < w->span+w->nspan; o++){
			e = o->start+o->len;
			if(o->start < q0){
				out[n] = *o;
				out[n++].len = (e < q0 ? e : q0) - o->start;
			}
			if(e > q1){
				out[n] = *o;
				out[n].start = o->start > q1 ? o->start : q1;
				out[n].len = e - out[n].start;
				n++;
			}
		}

	for(p = s; p != nil; p = nl){
		if((nl = strchr(p, '\n')) != nil)
			*nl++ = '\0';
		if(tokenize(p, f, nelem(f)) < 3)
			continue;
		if(!isdigit((uchar)f[0][0]) || !isdigit((uchar)f[1][0]) || !isalpha((uchar)f[2][0]))
			continue;
		start = strtoul(f[0], nil, 10);
		len = strtoul(f[1], nil, 10);
		if(len == 0 || start >= q1-q0)
			continue;
		start += q0;
		if(len > q1-start)
			len = q1-start;
		out[n].start = start;
		out[n].len = len;
		out[n].pal = spanname(w, f[2]);
		n++;
	}
	free(s);

	sortspans(out, n);
	free(w->span);
	w->span = out;
	w->nspan = n;
}

/* called with w locked, as a written spans file is closed */
void
winspansflush(Window *w, char *buf, int nbuf, int hasaddr, Range addr)
{
	parsespans(w, buf, nbuf, hasaddr, addr);
	winframesync(w);
}

/* called with w locked, as a written styles file is closed */
void
winstylesflush(Window *w, char *buf, int nbuf)
{
	parsestyles(buf, nbuf, &w->styles, &w->nstyles);
	winrecolor(w);
	xfidlog(w, "styles");
}

void
themeload(char *file)
{
	char *b;
	int fd, n, m;

	if((fd = open(file, OREAD)) < 0){
		fprint(2, "acme: %s: %r\n", file);
		return;
	}
	b = nil;
	m = 0;
	for(;;){
		b = erealloc(b, m+8192);
		if((n = read(fd, b+m, 8192)) <= 0)
			break;
		m += n;
	}
	if(n < 0)
		fprint(2, "acme: %s: %r\n", file);
	close(fd);
	parsestyles(b, m, &theme, &ntheme);
	free(b);
}

/*
 * The theme in effect: for each name acme draws, the theme's entry, or
 * acme's, with tag and body whole; then the theme's other entries.
 */
char*
themeprint(void)
{
	Fmt f;
	Style s, *e;
	int i;

	fmtstrinit(&f);
	for(i = 0; i < nelem(defstyle); i++){
		s = defstyle[i];
		if(isname(s.name, stacknames, nelem(stacknames)))
			resolve(nil, Ltheme, s.name, 1, Nocolor, Nocolor, &s.fg, &s.bg);
		else if((e = layer(nil, Ltheme, s.name)) != nil)
			s = *e;
		fmtstyle(&f, &s);
	}
	for(i = 0; i < ntheme; i++)
		if(findstyle(defstyle, nelem(defstyle), theme[i].name) < 0)
			fmtstyle(&f, &theme[i]);
	return fmtstrflush(&f);
}

/* redraw t in place in the colors given */
static void
tagrecolor(Text *t, Image **cols)
{
	memmove(t->fr.cols, cols, NCOL*sizeof cols[0]);
	frinittick(&t->fr);
	textresize(t, t->all, TRUE);
}

/*
 * Called as the root's styles file is closed: repaint everything in place.
 * Like a resize, it takes the row and no window's lock: acme's threads
 * share a proc, so none runs while this draws.
 */
void
themeflush(char *buf, int nbuf)
{
	Column *c;
	Rectangle r;
	int i, j;

	qlock(&row.lk);
	parsestyles(buf, nbuf, &theme, &ntheme);
	themecols();
	tagrecolor(&row.tag, tagcols);
	if(row.ncol == 0){
		r = row.r;
		r.min.y = row.tag.all.max.y + Border;
		draw(screen, r, textcols[BACK], nil, ZP);
	}
	for(i = 0; i < row.ncol; i++){
		c = row.col[i];
		tagrecolor(&c->tag, tagcols);
		draw(screen, c->tag.scrollr, stylecolor(nil, "button", "tag"), nil, ZP);
		if(c->nw == 0){
			r = c->r;
			r.min.y = c->tag.all.max.y + Border;
			draw(screen, r, textcols[BACK], nil, ZP);
		}
		for(j = 0; j < c->nw; j++){
			winrecolor(c->w[j]);
			xfidlog(c->w[j], "styles");
		}
	}
	flushimage(display, 1);
	qunlock(&row.lk);
}
