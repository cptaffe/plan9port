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

/*
 * Text inserted inside a span splits it, and text inserted at a span's
 * start goes before it: either way it takes entry 0, as acme's spans do.
 */
void
frstyleinsert(Frame *f, ulong p0, ulong n)
{
	Frspan *s, *ns;
	ulong p, o;
	int i, add;

	if(f->nspan == 0 || n == 0)
		return;
	p = 0;
	for(i = 0; i < f->nspan-1 && p0 >= p+f->span[i].nrune; i++)
		p += f->span[i].nrune;
	s = &f->span[i];
	o = p0 - p;
	if(o > s->nrune)
		o = s->nrune;
	if(s->pal == 0){
		s->nrune += n;
		return;
	}
	add = o > 0 && o < s->nrune ? 2 : 1;
	ns = realloc(f->span, (f->nspan+add)*sizeof f->span[0]);
	if(ns == nil){
		f->span[i].nrune += n;
		return;
	}
	f->span = ns;
	s = &ns[i];
	if(o == 0){
		memmove(s+1, s, (f->nspan-i)*sizeof s[0]);
		s->pal = 0;
		s->nrune = n;
	}else if(o == s->nrune){
		memmove(s+2, s+1, (f->nspan-i-1)*sizeof s[0]);
		s[1].pal = 0;
		s[1].nrune = n;
	}else{
		memmove(s+3, s+1, (f->nspan-i-1)*sizeof s[0]);
		s[2].pal = s->pal;
		s[2].nrune = s->nrune - o;
		s->nrune = o;
		s[1].pal = 0;
		s[1].nrune = n;
	}
	f->nspan += add;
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
