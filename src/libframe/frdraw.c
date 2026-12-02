#include <u.h>
#include <libc.h>
#include <draw.h>
#include <mouse.h>
#include <frame.h>

static int
nbytes(char *s0, int nr)
{
	char *s;
	Rune r;

	s = s0;
	while(--nr >= 0)
		s += chartorune(&r, s);
	return s-s0;
}

static Image**
palcols(Frame *f, int p)
{
	if(f->pal == nil || p < 0 || p >= f->npal)
		return f->cols;
	return f->pal + p*NCOL;
}

static Image**
spancols(Frame *f, int si)
{
	return palcols(f, si < f->nspan ? f->span[si].pal : 0);
}

/*
 * drawrange draws [p0, p1), stepping through the boxes and spans together.
 * With force set, it draws the range selected if sel is, whatever f->p0 and f->p1.
 * The space right of a newline is empty, so it is drawn in the base colors.
 */
static Point
drawrange(Frame *f, Point pt, ulong p0, ulong p1, int force, int sel)
{
	Frbox *b;
	Image **cols, **c, *back, *text;
	ulong p, q, b0, b1, s0, s1, sq;
	int bi, si, n, w, x, trimmed, issel;
	char *ptr;
	Point qt;

	if(p0 >= p1 || f->b == nil)
		return pt;
	b0 = 0;
	for(bi = 0; bi < f->nbox; bi++){
		if(b0+NRUNE(&f->box[bi]) > p0)
			break;
		b0 += NRUNE(&f->box[bi]);
	}
	if(bi == f->nbox)
		return pt;
	s0 = 0;
	for(si = 0; si < f->nspan; si++){
		if(s0+f->span[si].nrune > p0)
			break;
		s0 += f->span[si].nrune;
	}
	cols = spancols(f, si);

	p = p0;
	trimmed = 0;
	issel = 0;
	while(p < p1 && bi < f->nbox){
		b = &f->box[bi];
		b1 = b0 + NRUNE(b);
		s1 = si < f->nspan ? s0+f->span[si].nrune : p1;
		sq = p1;
		if(!force){
			if(f->p0 > p && f->p0 < sq)
				sq = f->p0;
			if(f->p1 > p && f->p1 < sq)
				sq = f->p1;
		}
		q = b1;
		if(s1 < q)
			q = s1;
		if(sq < q)
			q = sq;
		if(p1 < q)
			q = p1;

		c = b->nrune < 0 ? f->cols : cols;
		issel = force ? sel : p >= f->p0 && p < f->p1;
		if(issel){
			back = c[HIGH];
			text = c[HTEXT];
		}else{
			back = c[BACK];
			text = c[TEXT];
		}
		if(p == b0){
			qt = pt;
			_frcklinewrap(f, &pt, b);
			if(pt.y > qt.y)
				draw(f->b, Rect(qt.x, qt.y, f->r.max.x, pt.y),
					issel ? f->cols[HIGH] : f->cols[BACK], nil, qt);
		}
		ptr = (char*)b->ptr;
		if(p > b0)
			ptr += nbytes(ptr, p-b0);
		n = q - p;
		trimmed = q < b1;
		if(b->nrune < 0 || n == b->nrune)
			w = b->wid;
		else
			w = stringnwidth(f->font, ptr, n);
		x = pt.x + w;
		if(x > f->r.max.x)
			x = f->r.max.x;
		draw(f->b, Rect(pt.x, pt.y, x, pt.y+f->font->height), back, nil, pt);
		if(b->nrune >= 0)
			stringnbg(f->b, pt, text, ZP, f->font, ptr, n, back, ZP);
		pt.x += w;
		p = q;
		if(p == b1){
			bi++;
			b0 = b1;
		}
		if(si < f->nspan && p >= s1){
			s0 = s1;
			si++;
			cols = spancols(f, si);
		}
	}
	if(!trimmed && p > p0 && bi > 0 && bi < f->nbox && f->box[bi-1].nrune > 0){
		qt = pt;
		_frcklinewrap(f, &pt, &f->box[bi]);
		if(pt.y > qt.y)
			draw(f->b, Rect(qt.x, qt.y, f->r.max.x, pt.y),
				issel ? f->cols[HIGH] : f->cols[BACK], nil, qt);
	}
	return pt;
}

Point
frdrawrange(Frame *f, Point pt, ulong p0, ulong p1)
{
	return drawrange(f, pt, p0, p1, 0, 0);
}

void
frdrawsel(Frame *f, Point pt, ulong p0, ulong p1, int issel)
{
	if(f->ticked)
		frtick(f, frptofchar(f, f->p0), 0);
	if(p0 == p1){
		frtick(f, pt, issel);
		return;
	}
	drawrange(f, pt, p0, p1, 1, issel);
}

Point
frdrawsel0(Frame *f, Point pt, ulong p0, ulong p1, Image *back, Image *text)
{
	Frbox *b;
	int    nb, nr, w, x, trim;
	Point  qt;
	uint   p;
	char  *ptr;

	if(p0 > p1)
		sysfatal("libframe: frdrawsel0 p0=%lud > p1=%lud", p0, p1);

	p    = 0;
	b    = f->box;
	trim = 0;
	for(nb = 0; nb < f->nbox && p < p1; nb++){
		nr = b->nrune;
		if(nr < 0)
			nr = 1;
		if(p + (uint)nr <= p0)
			goto Continue;
		if(p >= p0){
			qt = pt;
			_frcklinewrap(f, &pt, b);
			if(pt.y > qt.y)
				draw(f->b, Rect(qt.x, qt.y, f->r.max.x, pt.y), back, nil, qt);
		}
		ptr = (char*)b->ptr;
		if(p < p0){
			ptr += nbytes(ptr, p0 - p);
			nr  -= (p0 - p);
			p    = p0;
		}
		trim = 0;
		if(p + (uint)nr > p1){
			nr  -= (p + nr) - p1;
			trim = 1;
		}
		if(b->nrune < 0 || nr == b->nrune) w = b->wid;
		else                               w = stringnwidth(f->font, ptr, nr);
		x = pt.x + w;
		if(x > f->r.max.x) x = f->r.max.x;
		draw(f->b, Rect(pt.x, pt.y, x, pt.y + f->font->height), back, nil, pt);
		if(b->nrune >= 0)
			stringnbg(f->b, pt, text, ZP, f->font, ptr, nr, back, ZP);
		pt.x += w;
	    Continue:
		b++;
		p += nr;
	}
	if(p1 > p0 && b > f->box && b < f->box + f->nbox && b[-1].nrune > 0 && !trim){
		qt = pt;
		_frcklinewrap(f, &pt, b);
		if(pt.y > qt.y)
			draw(f->b, Rect(qt.x, qt.y, f->r.max.x, pt.y), back, nil, qt);
	}
	return pt;
}

void
frredraw(Frame *f)
{
	int   ticked;
	Point pt;

	ticked = f->ticked;
	if(ticked)
		frtick(f, frptofchar(f, f->p0), 0);

	pt = frptofchar(f, 0);
	frdrawrange(f, pt, 0, f->nchars);

	if(ticked)
		frtick(f, frptofchar(f, f->p0), 1);
	else if(f->p0 == f->p1)
		frtick(f, frptofchar(f, f->p0), 1);
}

static void
_frtick(Frame *f, Point pt, int ticked)
{
	Rectangle r;

	if(f->ticked == ticked || f->tick == 0 || !ptinrect(pt, f->r))
		return;
	pt.x -= f->tickscale;
	r = Rect(pt.x, pt.y, pt.x + FRTICKW*f->tickscale, pt.y + f->font->height);
	if(r.max.x > f->r.max.x)
		r.max.x = f->r.max.x;
	if(ticked){
		draw(f->tickback, f->tickback->r, f->b, nil, pt);
		draw(f->b, r, f->tick, nil, ZP);
	}else
		draw(f->b, r, f->tickback, nil, ZP);
	f->ticked = ticked;
}

void
frtick(Frame *f, Point pt, int ticked)
{
	if(f->tickscale != scalesize(f->display, 1)){
		if(f->ticked)
			_frtick(f, pt, 0);
		frinittick(f);
	}
	_frtick(f, pt, ticked);
}

Point
_frdraw(Frame *f, Point pt)
{
	Frbox *b;
	int    nb, n;

	for(b = f->box, nb = 0; nb < f->nbox; nb++, b++){
		_frcklinewrap0(f, &pt, b);
		if(pt.y == f->r.max.y){
			f->nchars -= _frstrlen(f, nb);
			_frdelbox(f, nb, f->nbox-1);
			break;
		}
		if(b->nrune > 0){
			n = _frcanfit(f, pt, b);
			if(n == 0)
				break;
			if(n != b->nrune){
				_frsplitbox(f, nb, n);
				b = &f->box[nb];
			}
			pt.x += b->wid;
		}else{
			if(b->bc == '\n'){
				pt.x  = f->r.min.x;
				pt.y += f->font->height;
			}else
				pt.x += _frnewwid(f, pt, b);
		}
	}
	return pt;
}

int
_frstrlen(Frame *f, int nb)
{
	int n;

	for(n = 0; nb < f->nbox; nb++)
		n += NRUNE(&f->box[nb]);
	return n;
}
