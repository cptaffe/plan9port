#include <u.h>
#include <libc.h>
#include <draw.h>
#include <mouse.h>
#include <frame.h>

/*
 * pal holds npal entries of NCOL images; the first becomes cols.
 * Each span colors nrune characters with entry pal.
 */
int
frsetstyle(Frame *f, int npal, Image **pal, int nspan, Frspan *span)
{
	Image **p;
	Frspan *s;

	p = nil;
	s = nil;
	if(npal > 0){
		p = malloc(npal*NCOL*sizeof p[0]);
		if(p == nil)
			return 0;
		memmove(p, pal, npal*NCOL*sizeof p[0]);
	}
	if(nspan > 0){
		s = malloc(nspan*sizeof s[0]);
		if(s == nil){
			free(p);
			return 0;
		}
		memmove(s, span, nspan*sizeof s[0]);
	}
	free(f->pal);
	free(f->span);
	f->pal = p;
	f->npal = npal;
	f->span = s;
	f->nspan = nspan;
	if(npal > 0)
		memmove(f->cols, f->pal, NCOL*sizeof f->cols[0]);
	return 1;
}

/* text inserted inside a span joins it; at a boundary, the span after it */
void
frstyleinsert(Frame *f, ulong p0, ulong n)
{
	Frspan *s, *e;
	ulong p;

	if(f->nspan == 0 || n == 0)
		return;
	p = 0;
	e = &f->span[f->nspan-1];
	for(s = f->span; s < e; s++){
		p += s->nrune;
		if(p0 < p)
			break;
	}
	s->nrune += n;
}

void
frstyledelete(Frame *f, ulong p0, ulong p1)
{
	Frspan *s;
	ulong p, off, n, d;
	int i;

	if(p0 >= p1)
		return;
	p = 0;
	for(i = 0; i < f->nspan; i++){
		if(p+f->span[i].nrune > p0)
			break;
		p += f->span[i].nrune;
	}
	off = p0 - p;
	n = p1 - p0;
	while(i < f->nspan && n > 0){
		s = &f->span[i];
		d = s->nrune - off;
		if(d > n)
			d = n;
		s->nrune -= d;
		n -= d;
		off = 0;
		if(s->nrune == 0){
			memmove(s, s+1, (f->nspan-i-1)*sizeof s[0]);
			f->nspan--;
		}else
			i++;
	}
}
