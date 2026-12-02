#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "../common/bench_time.h"
#include "leptris.h"
#include "pugixml.hpp"
static double now_us(void){return bench_wall_us();}
/* snprintf accumulator that can never run past the buffer: clamps
 * on truncation so the (buf + off, cap - off) pairs stay in range. */
static size_t snappend(char* buf, size_t off, size_t cap,
                       const char* fmt, ...) {
    if (off >= cap - 1) return off;
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf + off, cap - off, fmt, ap);
    va_end(ap);
    if (r < 0) return off + 1;               /* error: don't stall */
    size_t add = (size_t)r;
    return (add > cap - off - 1) ? cap - 1 : off + add;
}

static void bench(const char* label, const char* xml, size_t n, int iters=30) {
    LeptrisStatus st=(LeptrisStatus)0;
    double bt=1e18;
    for(int r=0;r<iters;r++){
        double t0=now_us(); LeptrisDocument d=leptris_parse_string(xml,n,&st);
        double dt=now_us()-t0; if(d){if(dt<bt)bt=dt; leptris_document_free(d);} else {printf("%-28s PARSE FAIL\n",label);return;}
    }
    double pt=1e18;
    for(int r=0;r<iters;r++){
        double t0=now_us(); pugi::xml_document pd;
        pd.load_buffer(xml,n,pugi::parse_default|pugi::parse_ws_pcdata);
        double dt=now_us()-t0; if(dt<pt)pt=dt;
    }
    printf("%-28s %6zuKB leptris=%8.1fus pugi=%8.1fus ratio=%.2fx  (leptris %.2f GB/s)\n",
           label, n/1024, bt, pt, bt/pt, n/bt/1000.0);
}
int main(void){
    /* P1: text throughput — 1 element, ~1MB of entity-free text */
    {   size_t cap=2u<<20; char* b=(char*)malloc(cap); size_t n=0;
        n=snappend(b,n,cap,"<r>");
        const char* word="lorem_ipsum_dolor_sit_amet_"; /* 27B */
        while (n < cap-64) { memcpy(b+n, word, 27); n+=27; b[n++]=' '; }
        n=snappend(b,n,cap,"</r>");
        bench("P1 text-stream (1 elem)", b, n, 15); free(b);
    }
    /* P2: per-element overhead — 100k tiny elements, minimal bytes */
    {   size_t cap=1u<<20; char* b=(char*)malloc(cap); size_t n=0;
        n=snappend(b,n,cap,"<r>");
        while (n < cap-8) n=snappend(b,n,cap,"<a/>");
        n=snappend(b,n,cap,"</r>");
        bench("P2 tiny-elements (100k)", b, n); free(b);
    }
    /* P3: per-attr overhead — 50k attrs spread over 5k elements */
    {   size_t cap=4u<<20; char* b=(char*)malloc(cap); size_t n=0;
        n=snappend(b,n,cap,"<r>");
        for (int e=0; e<5000 && n<cap-4096; e++) {
            n=snappend(b,n,cap,"<e");
            for (int a=0;a<10;a++) {
                char attr[32];
                int alen = snprintf(attr, sizeof attr, " k%d='v%d'", a, e);
                if (alen > 0 && (size_t)alen < sizeof attr)
                    n = snappend(b, n, cap, "%s", attr);
            }
            n=snappend(b,n,cap,"/>");
        }
        n=snappend(b,n,cap,"</r>");
        bench("P3 attrs (5k x 10)", b, n); free(b);
    }
    /* P4: per-text-node overhead — 25k short text nodes */
    {   size_t cap=1u<<20; char* b=(char*)malloc(cap); size_t n=0;
        n=snappend(b,n,cap,"<r>");
        while (n < cap-32) n=snappend(b,n,cap,"<i>ab</i>");
        n=snappend(b,n,cap,"</r>");
        bench("P4 text-nodes (25k)", b, n); free(b);
    }
    /* P5: size scaling of P2 shape (throughput curve) */
    for (int scale = 1; scale <= 8; scale *= 8) {
        size_t cap=(size_t)(120000*scale)+64; char* b=(char*)malloc(cap); size_t n=0;
        n=snappend(b,n,cap,"<r>");
        while (n < cap-8) n=snappend(b,n,cap,"<a/>");
        n=snappend(b,n,cap,"</r>");
        char lbl[64]; snprintf(lbl,64,"P5 elements x%dk", 120*scale);
        bench(lbl, b, n, scale==8?10:20); free(b);
    }
    /* P6: pretty-printed — one ws-only text node per element.
     * Default keeps them (libxml2-faithful). P6b drops them via
     * LEPTRIS_PARSE_DROP_WS_TEXT (pugixml-default semantics). */
    {   size_t cap=1u<<20; char* b=(char*)malloc(cap); size_t n=0;
        n=snappend(b,n,cap,"<r>\n");
        while (n < cap-32) n=snappend(b,n,cap,"  <a/>\n");
        n=snappend(b,n,cap,"</r>\n");
        bench("P6 pretty-ws elements", b, n);
        double bt=1e18;
        for(int r=0;r<30;r++){
            LeptrisStatus st=(LeptrisStatus)0; double t0=now_us();
            LeptrisDocument d=leptris_parse_string_flags(
                b,n,LEPTRIS_PARSE_DROP_WS_TEXT,&st);
            double dt=now_us()-t0;
            if(d){if(dt<bt)bt=dt; leptris_document_free(d);} }
        double pt=1e18;
        for(int r=0;r<30;r++){
            double t0=now_us(); pugi::xml_document pd; pd.load_buffer(b,n);
            double dt=now_us()-t0; if(dt<pt)pt=dt; }
        printf("%-28s %6zuKB leptris=%8.1fus pugi=%8.1fus ratio=%.2fx  (DROP_WS)\n",
               "P6b pretty, DROP_WS flag", n/1024, bt, pt, bt/pt);
        free(b);
    }
    return 0;
}
