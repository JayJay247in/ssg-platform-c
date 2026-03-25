/*
 * ============================================================
 *  main.c — Static Site Platform CLI
 *  C Projects Series — Project #19
 *
 *  Commands:
 *    ./ssg build          Generate HTML from content/
 *    ./ssg serve          Build then serve public/ via HTTP
 *    ./ssg watch          Build + serve + auto-rebuild on change
 *    ./ssg new <name>     Scaffold a new post/page
 *    ./ssg clean          Remove all generated files in public/
 *    ./ssg init           Create default project structure
 *
 *  Options:
 *    --port N             HTTP port (default: 8080)
 *    --content dir        Input directory (default: content/)
 *    --output  dir        Output directory (default: public/)
 *    --threads N          Server worker threads (default: 4)
 *    --incremental        Only rebuild changed files
 *    --clean              Wipe output dir before build
 *    --poll N             Watch poll interval seconds (default: 2)
 *
 *  Compile: gcc main.c parser.c server.c -o ssg -lpthread -Wall
 *  Run:     ./ssg serve
 * ============================================================
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <signal.h>
#include <time.h>
#include <ctype.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "parser.h"
#include "server.h"

/* ──────────────────────────────────────────
   CONSTANTS
────────────────────────────────────────── */
#define MAX_PATH     512
#define MAX_PAGES    256
#define MAX_CFG      32
#define MAX_CFG_KEY  64
#define MAX_CFG_VAL  256
#define PARSER_OUT_SIZE (PARSER_MAX * 4)

/* ──────────────────────────────────────────
   COLOUR
────────────────────────────────────────── */
#define C_BOLD   "\033[1m"
#define C_GREEN  "\033[32m"
#define C_CYAN   "\033[36m"
#define C_YELLOW "\033[33m"
#define C_RED    "\033[31m"
#define C_GRAY   "\033[90m"
#define C_RESET  "\033[0m"

/* ──────────────────────────────────────────
   CONFIG STORE
────────────────────────────────────────── */
typedef struct { char key[MAX_CFG_KEY]; char val[MAX_CFG_VAL]; } CfgEntry;
static CfgEntry config[MAX_CFG];
static int cfg_count = 0;

const char *cfg(const char *key, const char *def) {
    for (int i=0;i<cfg_count;i++)
        if (!strcmp(config[i].key,key)) return config[i].val;
    return def;
}

void cfg_set(const char *k, const char *v) {
    for (int i=0;i<cfg_count;i++) {
        if (!strcmp(config[i].key,k)) {
            strncpy(config[i].val,v,MAX_CFG_VAL-1); return;
        }
    }
    if (cfg_count<MAX_CFG) {
        strncpy(config[cfg_count].key,k,MAX_CFG_KEY-1);
        strncpy(config[cfg_count].val,v,MAX_CFG_VAL-1);
        cfg_count++;
    }
}

void load_config(const char *content_dir) {
    /* Defaults */
    cfg_set("site_name",  "My Site");
    cfg_set("site_desc",  "Built with SSG Platform in C");
    cfg_set("author",     "Author");
    cfg_set("base_url",   "");

    char path[MAX_PATH];
    snprintf(path,MAX_PATH,"%s/site.cfg",content_dir);
    FILE *fp=fopen(path,"r"); if(!fp) return;

    char line[512];
    while (fgets(line,sizeof(line),fp)) {
        int l=(int)strlen(line);
        while (l>0&&(line[l-1]=='\n'||line[l-1]=='\r'||line[l-1]==' ')) line[--l]='\0';
        if (!line[0]||line[0]=='#') continue;
        char *eq=strchr(line,'='); if(!eq) continue;
        *eq='\0'; char *k=line, *v=eq+1;
        while (isspace(*k)) k++;
        while (isspace(*v)) v++;
        int kl=(int)strlen(k); while(kl>0&&isspace(k[kl-1])) k[--kl]='\0';
        cfg_set(k,v);
    }
    fclose(fp);
}

/* ──────────────────────────────────────────
   PAGE REGISTRY (for nav auto-generation)
────────────────────────────────────────── */
typedef struct { char slug[MAX_PATH]; char title[256]; char filename[MAX_PATH]; } Page;
static Page pages[MAX_PAGES];
static int  page_count = 0;

void get_slug(const char *fn, char *slug) {
    strncpy(slug,fn,MAX_PATH-1);
    char *dot=strrchr(slug,'.'); if(dot)*dot='\0';
}

void change_ext(const char *in, char *out, const char *ext) {
    strncpy(out,in,MAX_PATH-1);
    char *dot=strrchr(out,'.'); if(dot) strcpy(dot,ext); else strncat(out,ext,MAX_PATH-strlen(out)-1);
}

void build_nav(char *nav, int nav_sz, const char *cur_slug) {
    int di=0;
    di+=snprintf(nav+di,nav_sz-di,"<ul class=\"nav\">\n");
    for (int i=0;i<page_count;i++) {
        int active=!strcmp(pages[i].slug,cur_slug);
        di+=snprintf(nav+di,nav_sz-di,
            "  <li%s><a href=\"%s\">%s</a></li>\n",
            active?" class=\"active\"":"",
            pages[i].filename,
            pages[i].title[0]?pages[i].title:pages[i].slug);
    }
    di+=snprintf(nav+di,nav_sz-di,"</ul>\n");
    nav[di]='\0';
}

/* Sort pages: index first, then alpha */
static int page_cmp(const void *a, const void *b) {
    const Page *pa=a, *pb=b;
    if (!strcmp(pa->slug,"index")) return -1;
    if (!strcmp(pb->slug,"index")) return  1;
    return strcmp(pa->slug,pb->slug);
}

/* ──────────────────────────────────────────
   COPY FILE (assets)
────────────────────────────────────────── */
void copy_file(const char *src, const char *dst) {
    FILE *in=fopen(src,"rb"),*out=fopen(dst,"wb");
    if (!in||!out){if(in)fclose(in);if(out)fclose(out);return;}
    char buf[65536]; size_t n;
    while ((n=fread(buf,1,sizeof(buf),in))>0) fwrite(buf,1,n,out);
    fclose(in); fclose(out);
}

void copy_dir(const char *src, const char *dst) {
    DIR *d=opendir(src); if(!d) return;
    mkdir(dst,0755);
    struct dirent *e;
    while ((e=readdir(d))!=NULL) {
        if (e->d_name[0]=='.') continue;
        char sf[MAX_PATH],df[MAX_PATH];
        snprintf(sf,MAX_PATH,"%s/%s",src,e->d_name);
        snprintf(df,MAX_PATH,"%s/%s",dst,e->d_name);
        struct stat st; if(stat(sf,&st)!=0) continue;
        if (S_ISDIR(st.st_mode)) copy_dir(sf,df);
        else copy_file(sf,df);
    }
    closedir(d);
}

/* ──────────────────────────────────────────
   FIRST PASS — collect all page titles
────────────────────────────────────────── */
void first_pass(const char *content_dir) {
    DIR *d=opendir(content_dir); if(!d) return;
    struct dirent *e;
    while ((e=readdir(d))!=NULL&&page_count<MAX_PAGES) {
        const char *n=e->d_name;
        if (n[0]=='.'||(!strstr(n,".md")&&!strstr(n,".txt"))) continue;
        if (!strcmp(n,"site.cfg")) continue;

        char slug[MAX_PATH],html[MAX_PATH],title[256]={0};
        get_slug(n,slug); change_ext(n,html,".html");

        char path[MAX_PATH]; snprintf(path,MAX_PATH,"%s/%s",content_dir,n);
        FILE *fp=fopen(path,"r");
        if (fp) {
            char line[512];
            while (fgets(line,sizeof(line),fp)) {
                int l=(int)strlen(line);
                while(l>0&&(line[l-1]=='\n'||line[l-1]=='\r')) line[--l]='\0';
                if (line[0]=='#'&&line[1]==' '){strncpy(title,line+2,255);break;}
            }
            fclose(fp);
        }
        if (!title[0]) strncpy(title,slug,255);

        strncpy(pages[page_count].slug,    slug, MAX_PATH-1);
        strncpy(pages[page_count].title,   title,255);
        strncpy(pages[page_count].filename,html, MAX_PATH-1);
        page_count++;
    }
    closedir(d);
    qsort(pages,page_count,sizeof(Page),page_cmp);
}

/* ──────────────────────────────────────────
   BUILD ONE PAGE
   Returns: 1=built, 0=skipped, -1=error
────────────────────────────────────────── */
int build_page(const char *content_dir, const char *output_dir,
               const char *filename, const char *tmpl_path,
               int incremental) {
    char src[MAX_PATH],dst[MAX_PATH];
    snprintf(src,MAX_PATH,"%s/%s",content_dir,filename);
    char html_name[MAX_PATH]; change_ext(filename,html_name,".html");
    snprintf(dst,MAX_PATH,"%s/%s",output_dir,html_name);

    /* Incremental: skip if output is newer than source */
    if (incremental) {
        struct stat ss,ds;
        if (stat(src,&ss)==0&&stat(dst,&ds)==0&&ds.st_mtime>ss.st_mtime) {
            printf("  " C_GRAY "[skip]" C_RESET " %s\n",filename);
            return 0;
        }
    }

    /* Read source */
    FILE *fp=fopen(src,"r"); if(!fp) return -1;
    char *md=calloc(1,PARSER_MAX);
    size_t n=fread(md,1,PARSER_MAX-1,fp); md[n]='\0'; fclose(fp);

    /* Parse Markdown → HTML */
    char *html    = calloc(1,PARSER_MAX);
    char  title[256]={0};
    md_to_html(md,html,PARSER_MAX,title);
    if (!title[0]) get_slug(filename,title);

    /* Build nav */
    char  slug[MAX_PATH]; get_slug(filename,slug);
    char *nav = calloc(1,PARSER_MAX);
    build_nav(nav,PARSER_MAX,slug);

    /* Apply template */
    char *out = calloc(1,PARSER_OUT_SIZE);
    apply_template(tmpl_path,html,title,slug,nav,out,PARSER_OUT_SIZE);

    /* Write output */
    FILE *of=fopen(dst,"w");
    if (of){fputs(out,of);fclose(of);}

    printf("  " C_GREEN "[build]" C_RESET " %-28s → %s\n",filename,html_name);

    free(md); free(html); free(nav); free(out);
    return 1;
}

/* ──────────────────────────────────────────
   BUILD SITE — full build pipeline
────────────────────────────────────────── */
int build_site(const char *content_dir, const char *output_dir,
               int incremental, int clean_first) {
    mkdir(content_dir,0755);
    mkdir(output_dir,0755);

    if (clean_first) {
        char cmd[MAX_PATH*2+32];
        snprintf(cmd,sizeof(cmd),"rm -rf %s && mkdir -p %s",output_dir,output_dir);
        system(cmd);
        printf("  [clean] Output directory cleared.\n");
    }

    /* Ensure default files exist */
    init_defaults(content_dir);

    load_config(content_dir);
    printf("  Site: " C_BOLD "%s" C_RESET "\n\n", cfg("site_name","My Site"));

    /* First pass: collect pages */
    page_count = 0;
    first_pass(content_dir);
    printf("  Pages: %d found\n\n", page_count);

    /* Template path */
    char tmpl[MAX_PATH];
    snprintf(tmpl,MAX_PATH,"%s/template/base.html",content_dir);

    /* Build each page */
    int built=0, skipped=0;
    DIR *d=opendir(content_dir); if(!d) return 0;
    struct dirent *e;
    while ((e=readdir(d))!=NULL) {
        const char *n=e->d_name;
        if (n[0]=='.'||(!strstr(n,".md")&&!strstr(n,".txt"))) continue;
        if (!strcmp(n,"site.cfg")) continue;
        int r=build_page(content_dir,output_dir,n,tmpl,incremental);
        if (r>0) built++; else if(r==0) skipped++;
    }
    closedir(d);

    /* Copy assets */
    const char *asset_dirs[]={"css","js","img","fonts",NULL};
    for (int i=0;asset_dirs[i];i++) {
        char src[MAX_PATH],dst[MAX_PATH];
        snprintf(src,MAX_PATH,"%s/%s",content_dir,asset_dirs[i]);
        snprintf(dst,MAX_PATH,"%s/%s",output_dir,asset_dirs[i]);
        DIR *ad=opendir(src); if(!ad) continue; closedir(ad);
        copy_dir(src,dst);
        printf("  " C_CYAN "[assets]" C_RESET " Copied %s/\n",asset_dirs[i]);
    }

    printf("\n  Build complete — Built: %d  Skipped: %d  Output: %s/\n\n",
           built,skipped,output_dir);
    return built;
}

/* ──────────────────────────────────────────
   WATCH — poll content/ for changes and rebuild
────────────────────────────────────────── */
volatile int watch_running = 1;

void watch_signal(int s) { (void)s; watch_running=0; }

/* Return the newest mtime across all .md files in dir */
time_t newest_mtime(const char *dir) {
    DIR *d=opendir(dir); if(!d) return 0;
    time_t newest=0;
    struct dirent *e;
    while ((e=readdir(d))!=NULL) {
        if (e->d_name[0]=='.') continue;
        if (!strstr(e->d_name,".md")&&!strstr(e->d_name,".txt")
            &&!strstr(e->d_name,".html")&&!strstr(e->d_name,".cfg")) continue;
        char path[MAX_PATH]; snprintf(path,MAX_PATH,"%s/%s",dir,e->d_name);
        struct stat st; if(stat(path,&st)==0&&st.st_mtime>newest) newest=st.st_mtime;
    }
    closedir(d);
    return newest;
}

void cmd_watch(const char *content_dir, const char *output_dir,
               int port, int poll_sec, int threads) {
    signal(SIGINT, watch_signal);

    printf(C_BOLD "\n  Watch mode" C_RESET " — polling every %ds\n", poll_sec);
    printf("  Content: %s   Output: %s\n\n", content_dir, output_dir);

    /* Initial build */
    build_site(content_dir, output_dir, 0, 0);

    /* Start server in a background thread */
    typedef struct { const char *docroot; int port; int threads; } SrvArgs;
    static SrvArgs sa;
    sa.docroot=output_dir; sa.port=port; sa.threads=threads;

    pthread_t srv_tid;
    extern void server_run(const char*, int, int);
    pthread_create(&srv_tid, NULL,
                   (void*(*)(void*))server_run,
                   (void*)output_dir);

    time_t last_change = newest_mtime(content_dir);
    char ts[32];

    while (watch_running) {
        sleep((unsigned)poll_sec);
        if (!watch_running) break;

        time_t cur = newest_mtime(content_dir);
        if (cur > last_change) {
            time_t now = time(NULL); struct tm *t=localtime(&now);
            strftime(ts,sizeof(ts),"%H:%M:%S",t);

            printf("\n  [%s] " C_YELLOW "Change detected" C_RESET
                   " — rebuilding...\n\n", ts);
            page_count = 0;
            build_site(content_dir, output_dir, 1, 0);
            last_change = cur;
        }
    }

    printf("\n  Watch stopped.\n");
}

/* ──────────────────────────────────────────
   SCAFFOLD — generate default project files
────────────────────────────────────────── */
/* Forward declare — defined below */
void init_defaults(const char *content_dir);

void cmd_init(const char *content_dir, const char *output_dir) {
    mkdir(content_dir,0755);
    mkdir(output_dir,0755);
    init_defaults(content_dir);
    printf("\n  Project initialised at '%s'.\n", content_dir);
    printf("  Edit content/index.md then run: ./ssg serve\n\n");
}

void init_defaults(const char *content_dir) {
    char p[MAX_PATH];

    /* site.cfg */
    snprintf(p,MAX_PATH,"%s/site.cfg",content_dir);
    if (access(p,F_OK)!=0) {
        FILE *f=fopen(p,"w");
        if (f) {
            fputs("site_name = My Awesome Site\n"
                  "site_desc = Built with SSG Platform in C — Project #19\n"
                  "author    = Your Name\n",f);
            fclose(f); printf("  " C_GREEN "[init]" C_RESET " Created site.cfg\n");
        }
    }

    /* template/base.html */
    snprintf(p,MAX_PATH,"%s/template",content_dir); mkdir(p,0755);
    snprintf(p,MAX_PATH,"%s/template/base.html",content_dir);
    if (access(p,F_OK)!=0) {
        FILE *f=fopen(p,"w");
        if (f) {
            fputs(
"<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n"
"  <meta charset=\"UTF-8\">\n"
"  <meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n"
"  <title>{{title}} — {{site_name}}</title>\n"
"  <meta name=\"description\" content=\"{{site_desc}}\">\n"
"  <link rel=\"stylesheet\" href=\"css/style.css\">\n"
"</head>\n<body>\n"
"  <header><div class=\"header-inner\">\n"
"    <a class=\"site-title\" href=\"index.html\">{{site_name}}</a>\n"
"    <nav>{{nav}}</nav>\n"
"  </div></header>\n"
"  <main><article>\n{{content}}\n  </article></main>\n"
"  <footer><p>{{site_name}} &mdash; {{author}} &mdash; {{date}}</p></footer>\n"
"</body>\n</html>\n",f);
            fclose(f); printf("  " C_GREEN "[init]" C_RESET " Created template/base.html\n");
        }
    }

    /* css/style.css */
    snprintf(p,MAX_PATH,"%s/css",content_dir); mkdir(p,0755);
    snprintf(p,MAX_PATH,"%s/css/style.css",content_dir);
    if (access(p,F_OK)!=0) {
        FILE *f=fopen(p,"w");
        if (f) {
            fputs(
"*,*::before,*::after{box-sizing:border-box;margin:0;padding:0}\n"
"body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',sans-serif;"
"line-height:1.7;color:#333;background:#fff}\n"
"header{background:#1a1a2e;color:#fff;padding:1rem 2rem;"
"position:sticky;top:0;z-index:100}\n"
".header-inner{max-width:900px;margin:0 auto;"
"display:flex;justify-content:space-between;align-items:center}\n"
".site-title{color:#e94560;font-size:1.4rem;font-weight:700;text-decoration:none}\n"
"nav ul.nav{list-style:none;display:flex;gap:1.5rem}\n"
"nav ul.nav li a{color:#ccc;text-decoration:none;font-size:.95rem}\n"
"nav ul.nav li a:hover,nav ul.nav li.active a{color:#e94560}\n"
"main{max-width:900px;margin:3rem auto;padding:0 2rem}\n"
"article{max-width:720px}\n"
"h1,h2,h3,h4,h5,h6{margin:2rem 0 .8rem;line-height:1.3;color:#1a1a2e}\n"
"h1{font-size:2.2rem;border-bottom:3px solid #e94560;padding-bottom:.5rem}\n"
"h2{font-size:1.6rem}h3{font-size:1.3rem}\n"
"p{margin:1rem 0}\n"
"a{color:#e94560;text-decoration:none}a:hover{text-decoration:underline}\n"
"code{font-family:Consolas,monospace;background:#f4f4f4;"
"padding:.1rem .4rem;border-radius:3px;font-size:.9em}\n"
"pre{background:#1a1a2e;color:#cdd3de;padding:1.5rem;"
"border-radius:8px;overflow-x:auto;margin:1.5rem 0}\n"
"pre code{background:none;padding:0;color:inherit;font-size:.9rem}\n"
"blockquote{border-left:4px solid #e94560;padding:.5rem 1.5rem;"
"margin:1.5rem 0;background:#fef9f9}\n"
"ul,ol{margin:1rem 0 1rem 2rem}li{margin:.3rem 0}\n"
"hr{border:none;border-top:2px solid #eee;margin:2rem 0}\n"
"img{max-width:100%;border-radius:4px}\n"
"footer{text-align:center;padding:2rem;color:#888;"
"font-size:.85rem;border-top:1px solid #eee;margin-top:4rem}\n"
"@media(max-width:640px){.header-inner{flex-direction:column;gap:.5rem}"
"main{padding:0 1rem}}\n",f);
            fclose(f); printf("  " C_GREEN "[init]" C_RESET " Created css/style.css\n");
        }
    }

    /* index.md */
    snprintf(p,MAX_PATH,"%s/index.md",content_dir);
    if (access(p,F_OK)!=0) {
        FILE *f=fopen(p,"w");
        if (f) {
            fputs(
"# Welcome to My Site\n\n"
"This site is powered by the **SSG Platform** — C Project #19.\n\n"
"## Features\n\n"
"- Built with pure C\n"
"- Markdown → HTML conversion\n"
"- Embedded HTTP server\n"
"- Auto-rebuild on file change\n\n"
"Visit the [About](about.html) page.\n\n"
"> No dependencies. No frameworks. Just C.\n",f);
            fclose(f); printf("  " C_GREEN "[init]" C_RESET " Created index.md\n");
        }
    }

    /* about.md */
    snprintf(p,MAX_PATH,"%s/about.md",content_dir);
    if (access(p,F_OK)!=0) {
        FILE *f=fopen(p,"w");
        if (f) {
            fputs(
"# About\n\n"
"This static site was generated using a platform written in C.\n\n"
"## How It Works\n\n"
"1. Markdown files in `content/` are parsed\n"
"2. HTML is injected into `template/base.html`\n"
"3. Output is written to `public/`\n"
"4. The embedded HTTP server serves `public/`\n\n"
"## The `watch` Command\n\n"
"Run `./ssg watch` and any change to a `.md` file will trigger\n"
"an automatic rebuild. Just refresh your browser.\n",f);
            fclose(f); printf("  " C_GREEN "[init]" C_RESET " Created about.md\n");
        }
    }
}

/* ──────────────────────────────────────────
   cmd_new — scaffold a new page
────────────────────────────────────────── */
void cmd_new(const char *content_dir, const char *name) {
    char path[MAX_PATH];
    snprintf(path,MAX_PATH,"%s/%s.md",content_dir,name);

    if (access(path,F_OK)==0) {
        printf(C_RED "  [!] File already exists: %s\n" C_RESET, path);
        return;
    }

    FILE *f=fopen(path,"w");
    if (!f) { perror("fopen"); return; }

    /* Capitalise name for title */
    char title[256]={0}; strncpy(title,name,255);
    title[0]=(char)toupper((unsigned char)title[0]);

    time_t now=time(NULL); struct tm *t=localtime(&now);
    char date[32]; strftime(date,sizeof(date),"%Y-%m-%d",t);

    fprintf(f,"# %s\n\n*Published: %s*\n\n"
              "Write your content here.\n\n"
              "## Section\n\nParagraph text.\n",title,date);
    fclose(f);

    printf("  " C_GREEN "[new]" C_RESET " Created %s\n", path);
    printf("  Edit it then run: ./ssg serve\n\n");
}

/* ──────────────────────────────────────────
   cmd_clean
────────────────────────────────────────── */
void cmd_clean(const char *output_dir) {
    char cmd[MAX_PATH*2+32];
    snprintf(cmd,sizeof(cmd),"rm -rf %s && mkdir -p %s",output_dir,output_dir);
    system(cmd);
    printf("  " C_GREEN "[clean]" C_RESET " Removed %s/\n\n", output_dir);
}

/* ──────────────────────────────────────────
   HELP
────────────────────────────────────────── */
void print_help(const char *prog) {
    printf("\n" C_BOLD "SSG Platform" C_RESET " — Static Site Generator + Server\n\n");
    printf("Usage: %s <command> [options]\n\n", prog);
    printf("Commands:\n");
    printf("  build          Build HTML from content/ → public/\n");
    printf("  serve          Build then serve public/ via HTTP\n");
    printf("  watch          Build + serve + auto-rebuild on change\n");
    printf("  new <name>     Create a new page scaffold\n");
    printf("  clean          Remove all generated files\n");
    printf("  init           Initialise a new project\n\n");
    printf("Options:\n");
    printf("  --port N        HTTP port (default: 8080)\n");
    printf("  --content dir   Input directory (default: content/)\n");
    printf("  --output dir    Output directory (default: public/)\n");
    printf("  --threads N     Server worker threads (default: 4)\n");
    printf("  --incremental   Only rebuild changed files\n");
    printf("  --clean         Wipe output before building\n");
    printf("  --poll N        Watch interval in seconds (default: 2)\n\n");
    printf("Examples:\n");
    printf("  %s init\n", prog);
    printf("  %s serve --port 3000\n", prog);
    printf("  %s watch --port 8080 --poll 1\n", prog);
    printf("  %s build --incremental\n", prog);
    printf("  %s new my-first-post\n\n", prog);
}

/* ──────────────────────────────────────────
   MAIN
────────────────────────────────────────── */
int main(int argc, char *argv[]) {
    if (argc < 2) { print_help(argv[0]); return 1; }

    char content_dir[MAX_PATH] = "content";
    char output_dir[MAX_PATH]  = "public";
    char cmd[64]   = {0};
    char arg1[256] = {0};
    int  port      = 8080;
    int  threads   = 4;
    int  incremental = 0;
    int  clean_first = 0;
    int  poll_sec  = 2;

    for (int i=1; i<argc; i++) {
        if      (!strcmp(argv[i],"--port")&&i+1<argc)     port=atoi(argv[++i]);
        else if (!strcmp(argv[i],"--content")&&i+1<argc)  strncpy(content_dir,argv[++i],MAX_PATH-1);
        else if (!strcmp(argv[i],"--output")&&i+1<argc)   strncpy(output_dir,argv[++i],MAX_PATH-1);
        else if (!strcmp(argv[i],"--threads")&&i+1<argc)  threads=atoi(argv[++i]);
        else if (!strcmp(argv[i],"--poll")&&i+1<argc)     poll_sec=atoi(argv[++i]);
        else if (!strcmp(argv[i],"--incremental"))         incremental=1;
        else if (!strcmp(argv[i],"--clean"))               clean_first=1;
        else if (!strcmp(argv[i],"--help")||!strcmp(argv[i],"-h")) { print_help(argv[0]); return 0; }
        else if (!cmd[0])  strncpy(cmd,argv[i],63);
        else if (!arg1[0]) strncpy(arg1,argv[i],255);
    }

    printf("\n╔══════════════════════════════════════════════════╗\n");
    printf("║   SSG Platform  (C Project #19)                 ║\n");
    printf("╚══════════════════════════════════════════════════╝\n\n");

    if (!strcmp(cmd,"init")) {
        cmd_init(content_dir,output_dir);

    } else if (!strcmp(cmd,"build")) {
        build_site(content_dir,output_dir,incremental,clean_first);

    } else if (!strcmp(cmd,"serve")) {
        build_site(content_dir,output_dir,incremental,clean_first);
        server_run(output_dir,port,threads);   /* blocks */

    } else if (!strcmp(cmd,"watch")) {
        /* watch spawns server internally */
        cmd_watch(content_dir,output_dir,port,poll_sec,threads);

    } else if (!strcmp(cmd,"new")) {
        if (!arg1[0]) { fprintf(stderr,"Usage: %s new <name>\n",argv[0]); return 1; }
        init_defaults(content_dir);
        cmd_new(content_dir,arg1);

    } else if (!strcmp(cmd,"clean")) {
        cmd_clean(output_dir);

    } else {
        fprintf(stderr,"Unknown command '%s'. Run --help.\n",cmd);
        return 1;
    }

    return 0;
}