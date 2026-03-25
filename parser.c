/*
 * parser.c — Markdown parser + template engine
 * SSG Platform (C Project #19)
 *
 * Markdown supported:
 *   # h1 through ###### h6 (with anchor IDs)
 *   **bold**  *italic*  `inline code`
 *   [link](url)  ![img](src)
 *   ```lang ... ``` code blocks
 *   > blockquote
 *   - / * unordered list   1. ordered list
 *   --- horizontal rule
 *   blank line paragraph separation
 *   < > & HTML escaping
 *
 * Template placeholders:
 *   {{content}} {{title}} {{site_name}} {{author}}
 *   {{date}} {{nav}} {{filename}} {{site_desc}}
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ctype.h>
#include "parser.h"

/* ──────────────────────────────────────────
   CONFIG (extern from main)
────────────────────────────────────────── */
extern const char *cfg(const char *key, const char *def);

/* ──────────────────────────────────────────
   INLINE PARSER: **bold** *italic* `code`
   [link](url) ![img](src)  HTML escaping
────────────────────────────────────────── */
static void parse_inline(const char *src, char *out, int out_sz) {
    int si = 0, di = 0, sl = (int)strlen(src);
    while (si < sl && di < out_sz - 8) {
        char c = src[si];

        /* Images: ![alt](url) */
        if (c == '!' && src[si+1] == '[') {
            char alt[256]={0}, url[512]={0};
            int j=si+2, k=0;
            while (src[j]&&src[j]!=']'&&k<255) alt[k++]=src[j++];
            if (src[j]==']'&&src[j+1]=='(') {
                j+=2; k=0;
                while (src[j]&&src[j]!=')'&&k<511) url[k++]=src[j++];
                if (src[j]==')') {
                    di+=snprintf(out+di,out_sz-di,"<img src=\"%s\" alt=\"%s\">",url,alt);
                    si=j+1; continue;
                }
            }
        }

        /* Links: [text](url) */
        if (c == '[') {
            char text[256]={0}, url[512]={0};
            int j=si+1, k=0;
            while (src[j]&&src[j]!=']'&&k<255) text[k++]=src[j++];
            if (src[j]==']'&&src[j+1]=='(') {
                j+=2; k=0;
                while (src[j]&&src[j]!=')'&&k<511) url[k++]=src[j++];
                if (src[j]==')') {
                    di+=snprintf(out+di,out_sz-di,"<a href=\"%s\">%s</a>",url,text);
                    si=j+1; continue;
                }
            }
        }

        /* Bold: **text** */
        if (c=='*'&&src[si+1]=='*') {
            const char *end=strstr(src+si+2,"**");
            if (end) {
                char inner[256]={0}; int il=(int)(end-(src+si+2));
                if (il<255) {
                    strncpy(inner,src+si+2,il);
                    di+=snprintf(out+di,out_sz-di,"<strong>%s</strong>",inner);
                    si=(int)(end-src)+2; continue;
                }
            }
        }

        /* Italic: *text* */
        if (c=='*'&&src[si+1]!='*') {
            const char *end=strchr(src+si+1,'*');
            if (end&&*(end+1)!='*') {
                char inner[256]={0}; int il=(int)(end-(src+si+1));
                if (il<255) {
                    strncpy(inner,src+si+1,il);
                    di+=snprintf(out+di,out_sz-di,"<em>%s</em>",inner);
                    si=(int)(end-src)+1; continue;
                }
            }
        }

        /* Inline code: `code` */
        if (c=='`') {
            const char *end=strchr(src+si+1,'`');
            if (end) {
                char inner[256]={0}; int il=(int)(end-(src+si+1));
                if (il<255) {
                    strncpy(inner,src+si+1,il);
                    di+=snprintf(out+di,out_sz-di,"<code>%s</code>",inner);
                    si=(int)(end-src)+1; continue;
                }
            }
        }

        /* HTML escape */
        if (c=='<'){memcpy(out+di,"&lt;",4);di+=4;si++;continue;}
        if (c=='>'){memcpy(out+di,"&gt;",4);di+=4;si++;continue;}
        if (c=='&'){memcpy(out+di,"&amp;",5);di+=5;si++;continue;}

        out[di++]=c; si++;
    }
    out[di]='\0';
}

/* ──────────────────────────────────────────
   BLOCK PARSER — converts full MD to HTML
────────────────────────────────────────── */
void md_to_html(const char *src, char *html, int html_sz, char *title) {
    char *buf = malloc(strlen(src)+1); strcpy(buf, src);

    /* Split into lines */
    char *lp[8192]; int lc=0;
    for (char *p=buf; *p&&lc<8191; ) {
        lp[lc++]=p;
        char *nl=strchr(p,'\n'); if(!nl) break;
        *nl='\0'; p=nl+1;
    }

    int di=0, in_ul=0, in_ol=0, in_code=0, in_bq=0, title_found=0;
    char ibuf[PARSER_MAX/4];

    for (int i=0; i<lc&&di<html_sz-512; i++) {
        char *line=lp[i];
        int ll=(int)strlen(line);
        while (ll>0&&(line[ll-1]=='\r'||line[ll-1]==' ')) line[--ll]='\0';

        /* Code fence ``` */
        if (!strncmp(line,"```",3)) {
            if (!in_code) {
                const char *lang=line+3;
                if (*lang) di+=snprintf(html+di,html_sz-di,"<pre><code class=\"language-%s\">",lang);
                else       di+=snprintf(html+di,html_sz-di,"<pre><code>");
                in_code=1;
            } else {
                di+=snprintf(html+di,html_sz-di,"</code></pre>\n");
                in_code=0;
            }
            continue;
        }
        if (in_code) {
            for (char *ch=line; *ch&&di<html_sz-8; ch++) {
                if (*ch=='<') di+=snprintf(html+di,html_sz-di,"&lt;");
                else if (*ch=='>') di+=snprintf(html+di,html_sz-di,"&gt;");
                else if (*ch=='&') di+=snprintf(html+di,html_sz-di,"&amp;");
                else html[di++]=*ch;
            }
            html[di++]='\n'; continue;
        }

        /* Horizontal rule */
        if (!strcmp(line,"---")||!strcmp(line,"***")) {
            if (in_ul){di+=snprintf(html+di,html_sz-di,"</ul>\n");in_ul=0;}
            if (in_ol){di+=snprintf(html+di,html_sz-di,"</ol>\n");in_ol=0;}
            di+=snprintf(html+di,html_sz-di,"<hr>\n"); continue;
        }

        /* Headings h1-h6 */
        if (line[0]=='#') {
            int lv=0;
            while (line[lv]=='#'&&lv<6) lv++;
            if (line[lv]==' ') {
                if (in_ul){di+=snprintf(html+di,html_sz-di,"</ul>\n");in_ul=0;}
                if (in_ol){di+=snprintf(html+di,html_sz-di,"</ol>\n");in_ol=0;}
                parse_inline(line+lv+1,ibuf,sizeof(ibuf));
                if (lv==1&&!title_found&&title) { strncpy(title,line+2,255); title_found=1; }
                char anchor[128]={0}; int ai=0;
                for (const char *t=line+lv+1; *t&&ai<126; t++) {
                    if (isalnum(*t)) anchor[ai++]=tolower(*t);
                    else if (*t==' ') anchor[ai++]='-';
                }
                di+=snprintf(html+di,html_sz-di,"<h%d id=\"%s\">%s</h%d>\n",lv,anchor,ibuf,lv);
                continue;
            }
        }

        /* Blockquote */
        if (line[0]=='>') {
            if (!in_bq){di+=snprintf(html+di,html_sz-di,"<blockquote>\n");in_bq=1;}
            parse_inline(line[1]==' '?line+2:line+1,ibuf,sizeof(ibuf));
            di+=snprintf(html+di,html_sz-di,"<p>%s</p>\n",ibuf); continue;
        } else if (in_bq){di+=snprintf(html+di,html_sz-di,"</blockquote>\n");in_bq=0;}

        /* Unordered list */
        if ((line[0]=='-'||line[0]=='*')&&line[1]==' ') {
            if (in_ol){di+=snprintf(html+di,html_sz-di,"</ol>\n");in_ol=0;}
            if (!in_ul){di+=snprintf(html+di,html_sz-di,"<ul>\n");in_ul=1;}
            parse_inline(line+2,ibuf,sizeof(ibuf));
            di+=snprintf(html+di,html_sz-di,"  <li>%s</li>\n",ibuf); continue;
        }

        /* Ordered list */
        if (isdigit(line[0])&&line[1]=='.'&&line[2]==' ') {
            if (in_ul){di+=snprintf(html+di,html_sz-di,"</ul>\n");in_ul=0;}
            if (!in_ol){di+=snprintf(html+di,html_sz-di,"<ol>\n");in_ol=1;}
            parse_inline(line+3,ibuf,sizeof(ibuf));
            di+=snprintf(html+di,html_sz-di,"  <li>%s</li>\n",ibuf); continue;
        }

        /* Close open lists */
        if (in_ul){di+=snprintf(html+di,html_sz-di,"</ul>\n");in_ul=0;}
        if (in_ol){di+=snprintf(html+di,html_sz-di,"</ol>\n");in_ol=0;}

        /* Blank line */
        if (ll==0){di+=snprintf(html+di,html_sz-di,"\n");continue;}

        /* Paragraph */
        parse_inline(line,ibuf,sizeof(ibuf));
        di+=snprintf(html+di,html_sz-di,"<p>%s</p>\n",ibuf);
    }

    if (in_ul) di+=snprintf(html+di,html_sz-di,"</ul>\n");
    if (in_ol) di+=snprintf(html+di,html_sz-di,"</ol>\n");
    if (in_bq) di+=snprintf(html+di,html_sz-di,"</blockquote>\n");
    if (in_code) di+=snprintf(html+di,html_sz-di,"</code></pre>\n");
    html[di]='\0';
    free(buf);
}

/* ──────────────────────────────────────────
   TEMPLATE ENGINE — {{key}} substitution
────────────────────────────────────────── */
void apply_template(const char *tmpl_path, const char *content,
                    const char *page_title, const char *slug,
                    const char *nav, char *output, int out_sz) {
    char date[64]; time_t now=time(NULL); struct tm *t=localtime(&now);
    strftime(date,sizeof(date),"%B %d, %Y",t);
    int di=0;

    FILE *fp = fopen(tmpl_path,"r");
    if (!fp) {
        /* Minimal fallback */
        di+=snprintf(output+di,out_sz-di,
            "<!DOCTYPE html><html><head><meta charset=\"UTF-8\">"
            "<title>%s — %s</title></head><body>"
            "<nav>%s</nav><main>%s</main></body></html>\n",
            page_title, cfg("site_name","My Site"), nav, content);
        return;
    }

    char line[2048];
    while (fgets(line,sizeof(line),fp)&&di<out_sz-4096) {
        if (!strstr(line,"{{")) {
            int ll=(int)strlen(line);
            if (di+ll<out_sz-1){memcpy(output+di,line,ll);di+=ll;}
            continue;
        }
        /* Replace all {{key}} in line */
        char rep[16384]={0}; int ri=0;
        for (int ci=0; line[ci]&&ri<(int)sizeof(rep)-1024; ) {
            if (line[ci]=='{'&&line[ci+1]=='{') {
                char *close=strstr(line+ci+2,"}}");
                if (!close){rep[ri++]=line[ci++];continue;}
                int kl=(int)(close-(line+ci+2));
                char key[64]={0}; strncpy(key,line+ci+2,kl<63?kl:63);
                const char *rv="";
                if (!strcmp(key,"content"))       rv=content;
                else if (!strcmp(key,"title"))     rv=page_title;
                else if (!strcmp(key,"site_name")) rv=cfg("site_name","My Site");
                else if (!strcmp(key,"site_desc")) rv=cfg("site_desc","");
                else if (!strcmp(key,"author"))    rv=cfg("author","");
                else if (!strcmp(key,"date"))      rv=date;
                else if (!strcmp(key,"filename"))  rv=slug;
                else if (!strcmp(key,"nav"))       rv=nav;
                int rl=(int)strlen(rv);
                if (ri+rl<(int)sizeof(rep)-2){memcpy(rep+ri,rv,rl);ri+=rl;}
                ci=(int)(close-line)+2;
            } else { rep[ri++]=line[ci++]; }
        }
        rep[ri]='\0';
        int rl=(int)strlen(rep);
        if (di+rl<out_sz-1){memcpy(output+di,rep,rl);di+=rl;}
    }
    fclose(fp);
    output[di]='\0';
}