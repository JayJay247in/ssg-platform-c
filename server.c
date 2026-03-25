/*
 * server.c — Embedded HTTP/1.1 server
 * SSG Platform (C Project #19)
 *
 * Stripped-down version of Project #16 (web server),
 * adapted to serve the SSG output directory.
 * Supports: GET/HEAD, MIME types, ETag caching,
 * keep-alive, thread pool, directory index.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <errno.h>
#include <time.h>
#include <ctype.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include "server.h"

#define SRV_RECV_BUF  8192
#define SRV_SEND_BUF  65536
#define SRV_MAX_PATH  512
#define SRV_KA_SEC    5
#define SRV_KA_REQS   100
#define SRV_BACKLOG   64

/* ── MIME types ── */
static const struct { const char *ext; const char *mime; } MIMES[] = {
    {".html","text/html; charset=utf-8"},
    {".htm","text/html; charset=utf-8"},
    {".css","text/css"},
    {".js","application/javascript"},
    {".json","application/json"},
    {".txt","text/plain; charset=utf-8"},
    {".png","image/png"},
    {".jpg","image/jpeg"},
    {".jpeg","image/jpeg"},
    {".gif","image/gif"},
    {".svg","image/svg+xml"},
    {".ico","image/x-icon"},
    {".webp","image/webp"},
    {".woff","font/woff"},
    {".woff2","font/woff2"},
    {".pdf","application/pdf"},
    {".mp4","video/mp4"},
    {NULL,"application/octet-stream"}
};

static const char *get_mime(const char *path) {
    const char *dot = strrchr(path,'.');
    if (!dot) return "application/octet-stream";
    for (int i=0; MIMES[i].ext; i++)
        if (!strcasecmp(dot,MIMES[i].ext)) return MIMES[i].mime;
    return "application/octet-stream";
}

/* ── Globals ── */
static int    srv_fd = -1;
static char   srv_docroot[SRV_MAX_PATH];

/* ── Job queue ── */
typedef struct Job { int fd; struct sockaddr_in addr; struct Job *next; } Job;
typedef struct {
    Job *head, *tail; int count;
    pthread_mutex_t lock; pthread_cond_t cond; int stop;
} JQ;
static JQ jq;
static long srv_requests = 0;
static pthread_mutex_t srv_stat_lock = PTHREAD_MUTEX_INITIALIZER;

/* ── Helpers ── */
static int srv_send_all(int fd, const char *b, int len) {
    int s=0;
    while (s<len) { int n=send(fd,b+s,len-s,MSG_NOSIGNAL); if(n<=0) return -1; s+=n; }
    return 0;
}

static void http_date(time_t t, char *b, int sz) {
    struct tm *g=gmtime(&t);
    strftime(b,sz,"%a, %d %b %Y %H:%M:%S GMT",g);
}

static void url_decode(const char *s, char *d, int sz) {
    int di=0;
    for (int si=0; s[si]&&di<sz-1; si++) {
        if (s[si]=='%'&&isxdigit(s[si+1])&&isxdigit(s[si+2])) {
            char h[3]={s[si+1],s[si+2],0};
            d[di++]=(char)strtol(h,NULL,16); si+=2;
        } else if (s[si]=='+') d[di++]=' ';
        else d[di++]=s[si];
    }
    d[di]='\0';
}

static void send_hdr(int fd, int code, const char *txt, const char *ct,
                     long clen, time_t lmod, const char *etag, int ka) {
    char buf[1024],db[64],lb[64];
    http_date(time(NULL),db,sizeof(db));
    http_date(lmod>0?lmod:time(NULL),lb,sizeof(lb));
    int n=snprintf(buf,sizeof(buf),
        "HTTP/1.1 %d %s\r\nDate: %s\r\nServer: SSG-Server/1.0\r\n"
        "Content-Type: %s\r\nConnection: %s\r\n",
        code,txt,db,ct,ka?"keep-alive":"close");
    if (lmod>0) n+=snprintf(buf+n,sizeof(buf)-n,"Last-Modified: %s\r\n",lb);
    if (etag&&etag[0]) n+=snprintf(buf+n,sizeof(buf)-n,"ETag: \"%s\"\r\n",etag);
    if (clen>=0) n+=snprintf(buf+n,sizeof(buf)-n,"Content-Length: %ld\r\n",clen);
    n+=snprintf(buf+n,sizeof(buf)-n,"\r\n");
    srv_send_all(fd,buf,n);
}

static void send_err(int fd, int code, const char *msg, int ka) {
    char body[512]; int bl=snprintf(body,sizeof(body),
        "<!DOCTYPE html><html><head><title>%d</title></head>"
        "<body><h1>%d %s</h1><p><small>SSG-Server/1.0</small></p></body></html>\n",
        code,code,msg);
    send_hdr(fd,code,msg,"text/html; charset=utf-8",bl,0,NULL,ka);
    srv_send_all(fd,body,bl);
}

static void serve_file(int fd, const char *fspath, const char *url,
                       const char *method, const char *ifnm, int ka,
                       const char *client_ip) {
    struct stat st;
    if (stat(fspath,&st)!=0) { send_err(fd,404,"Not Found",ka); return; }

    if (S_ISDIR(st.st_mode)) {
        char idx[SRV_MAX_PATH]; snprintf(idx,SRV_MAX_PATH,"%s/index.html",fspath);
        if (stat(idx,&st)==0) fspath=idx;
        else { send_err(fd,403,"Forbidden",ka); return; }
    }

    char etag[32]; snprintf(etag,sizeof(etag),"%lx-%lx",(long)st.st_size,(long)st.st_mtime);
    if (ifnm[0]&&!strcmp(ifnm,etag)) {
        send_hdr(fd,304,"Not Modified",get_mime(fspath),-1,st.st_mtime,etag,ka);
        return;
    }

    long fsz=(long)st.st_size;
    send_hdr(fd,200,"OK",get_mime(fspath),fsz,st.st_mtime,etag,ka);

    pthread_mutex_lock(&srv_stat_lock); srv_requests++; pthread_mutex_unlock(&srv_stat_lock);
    printf("  %s GET %s 200\n", client_ip, url); fflush(stdout);

    if (!strcmp(method,"HEAD")) return;

    FILE *fp=fopen(fspath,"rb"); if(!fp) return;
    char buf[SRV_SEND_BUF]; size_t n;
    while ((n=fread(buf,1,sizeof(buf),fp))>0) srv_send_all(fd,buf,(int)n);
    fclose(fp);
}

/* ── Request handler ── */
static void handle(int fd, struct sockaddr_in *ca) {
    char ip[INET_ADDRSTRLEN]; inet_ntop(AF_INET,&ca->sin_addr,ip,sizeof(ip));
    char buf[SRV_RECV_BUF];
    struct timeval tv={SRV_KA_SEC,0};
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));

    for (int rn=0; rn<SRV_KA_REQS; rn++) {
        int n=recv(fd,buf,sizeof(buf)-1,0); if(n<=0) break; buf[n]='\0';

        char method[16]={0}, raw_path[SRV_MAX_PATH]={0}, ver[16]={0};
        if (sscanf(buf,"%15s %511s %15s",method,raw_path,ver)!=3) break;

        char path[SRV_MAX_PATH]={0}; url_decode(raw_path,path,sizeof(path));
        char *qs=strchr(path,'?'); if(qs)*qs='\0';

        /* Security: block path traversal */
        if (strstr(path,"..")) { send_err(fd,403,"Forbidden",0); break; }

        /* Extract If-None-Match */
        char ifnm[64]={0};
        const char *inm=strstr(buf,"If-None-Match:");
        if (inm) {
            inm+=14; while(*inm==' ')inm++;
            int j=0; while(*inm&&*inm!='\r'&&*inm!='\n'&&j<63){
                if(*inm!='"') ifnm[j++]=*inm; inm++;
            }
        }

        /* Connection header */
        int ka=1;
        const char *ch=strstr(buf,"Connection:");
        if (ch&&strstr(ch,"close")) ka=0;
        if (!strcmp(ver,"HTTP/1.0")&&!strstr(buf,"keep-alive")) ka=0;

        /* Build filesystem path */
        char fspath[SRV_MAX_PATH];
        snprintf(fspath,sizeof(fspath),"%s%s",
                 srv_docroot, strcmp(path,"/")==0?"":path);
        int pl=(int)strlen(fspath);
        if (pl>1&&fspath[pl-1]=='/') fspath[pl-1]='\0';

        if (!strcmp(method,"GET")||!strcmp(method,"HEAD"))
            serve_file(fd,fspath,path,method,ifnm,ka,ip);
        else
            send_err(fd,405,"Method Not Allowed",ka);

        if (!ka) break;
    }
    close(fd);
}

/* ── Thread pool ── */
static void qpush(int fd, struct sockaddr_in *a) {
    Job *j=malloc(sizeof(Job)); j->fd=fd; j->addr=*a; j->next=NULL;
    pthread_mutex_lock(&jq.lock);
    if(jq.tail) jq.tail->next=j; else jq.head=j;
    jq.tail=j; jq.count++;
    pthread_cond_signal(&jq.cond);
    pthread_mutex_unlock(&jq.lock);
}
static Job *qpop() {
    pthread_mutex_lock(&jq.lock);
    while (!jq.head&&!jq.stop) pthread_cond_wait(&jq.cond,&jq.lock);
    if (jq.stop&&!jq.head){pthread_mutex_unlock(&jq.lock);return NULL;}
    Job *j=jq.head; jq.head=j->next; if(!jq.head)jq.tail=NULL; jq.count--;
    pthread_mutex_unlock(&jq.lock); return j;
}
static void *worker(void *a) {
    (void)a;
    for(;;){Job *j=qpop(); if(!j) break; handle(j->fd,&j->addr); free(j);}
    return NULL;
}

/* ── Public entry point ── */
void server_run(const char *docroot, int port, int threads) {
    strncpy(srv_docroot, docroot, SRV_MAX_PATH-1);
    signal(SIGPIPE, SIG_IGN);

    memset(&jq,0,sizeof(jq));
    pthread_mutex_init(&jq.lock,NULL);
    pthread_cond_init(&jq.cond,NULL);

    pthread_t *w = malloc(threads * sizeof(pthread_t));
    for (int i=0;i<threads;i++) pthread_create(&w[i],NULL,worker,NULL);

    srv_fd=socket(AF_INET,SOCK_STREAM,0);
    int opt=1; setsockopt(srv_fd,SOL_SOCKET,SO_REUSEADDR,&opt,sizeof(opt));

    struct sockaddr_in addr={0};
    addr.sin_family=AF_INET; addr.sin_port=htons((uint16_t)port); addr.sin_addr.s_addr=INADDR_ANY;
    bind(srv_fd,(struct sockaddr*)&addr,sizeof(addr));
    listen(srv_fd,SRV_BACKLOG);

    printf("\n  Serving " "\033[32m" "%s" "\033[0m" " → " "\033[36m"
           "http://localhost:%d/" "\033[0m" "\n",
           docroot, port);
    printf("  Press Ctrl+C to stop\n\n");

    while (1) {
        struct sockaddr_in ca; socklen_t cl=sizeof(ca);
        int cfd=accept(srv_fd,(struct sockaddr*)&ca,&cl);
        if (cfd<0){if(errno==EINTR)break;continue;}
        qpush(cfd,&ca);
    }

    pthread_mutex_lock(&jq.lock); jq.stop=1; pthread_cond_broadcast(&jq.cond);
    pthread_mutex_unlock(&jq.lock);
    for (int i=0;i<threads;i++) pthread_join(w[i],NULL);
    free(w);
    close(srv_fd); srv_fd=-1;
}