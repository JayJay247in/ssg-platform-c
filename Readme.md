# SSG Platform in C (Hugo + Nginx, mini version)

> **C Projects Series — Project #19 (Capstone)**  
> A complete static site platform: Markdown parser, template engine, embedded HTTP server, file watcher with auto-rebuild, and a unified CLI. Combines Project #15 (SSG), #16 (Web Server), and #17 (CLI Tools) into one tool that works like a mini Hugo + Nginx.

---

## Architecture

```
content/ (.md files + site.cfg)
         │
         ▼
   [ SSG Engine ]       parser.c
   Markdown → HTML
   Template injection
   Auto-nav generation
         │
         ▼
public/ (HTML + CSS + assets)
         │
         ▼
   [ HTTP Server ]      server.c
   Static file serving
   ETag caching
   Thread pool
         │
         ▼
Browser  http://localhost:8080/
```

---

## Files

```
ssg-platform-c/
├── main.c      CLI dispatcher + build pipeline + file watcher
├── parser.c    Markdown→HTML parser + {{placeholder}} template engine
├── parser.h    Parser interface
├── server.c    Embedded HTTP/1.1 server (thread pool, ETag, keep-alive)
├── server.h    Server interface
└── README.md
```

---

## What This Project Combines

| Source Project | Contribution |
|---|---|
| #15 Static Site Generator | Two-pass build, Markdown parser, template engine |
| #16 Web Server | HTTP/1.1 server, MIME types, ETag caching, thread pool |
| #17 CLI Tools | `opendir`/`stat` traversal, mtime polling for watcher |

---

## How to Compile

```bash
gcc main.c parser.c server.c -o ssg -lpthread -Wall
```

---

## Commands

| Command | Description |
|---|---|
| `./ssg init` | Create default project structure and sample pages |
| `./ssg build` | Parse all `.md` files → generate `public/` HTML |
| `./ssg serve` | Build then serve `public/` via embedded HTTP server |
| `./ssg watch` | Build + serve + auto-rebuild when files change |
| `./ssg new <name>` | Scaffold a new page with today's date |
| `./ssg clean` | Remove all generated files from `public/` |

### Options

| Flag | Default | Description |
|---|---|---|
| `--port N` | 8080 | HTTP port |
| `--content dir` | `content/` | Source directory |
| `--output dir` | `public/` | Generated output directory |
| `--threads N` | 4 | Server worker threads |
| `--incremental` | off | Skip unchanged files |
| `--clean` | off | Wipe output before building |
| `--poll N` | 2 | Watch interval in seconds |

---

## Quickstart

```bash
gcc main.c parser.c server.c -o ssg -lpthread -Wall

./ssg init           # scaffold project
./ssg serve          # build + serve at localhost:8080
./ssg watch          # build + serve + auto-rebuild
./ssg new my-post    # create a new page
```

---

## Project Structure (from `init`)

```
content/
  ├── site.cfg              key = value config
  ├── index.md              home page
  ├── about.md              about page
  ├── template/base.html    HTML template
  └── css/style.css         default stylesheet

public/                     generated output
  ├── index.html
  ├── about.html
  └── css/style.css
```

---

## Example Session

```
$ ./ssg serve

  Site: My Awesome Site

  Pages: 2 found
  [build] index.md   → index.html
  [build] about.md   → about.html
  [assets] Copied css/

  Build complete — Built: 2  Skipped: 0

  Serving public → http://localhost:8080/
  Press Ctrl+C to stop

  127.0.0.1 GET /index.html 200
  127.0.0.1 GET /css/style.css 200
```

```
$ ./ssg watch --poll 1

  [14:22:35] Change detected — rebuilding...
  [skip] about.md
  [build] index.md → index.html
  Build complete — Built: 1  Skipped: 1
```

---

## Key Concepts Explained

### Separation of Concerns — Three Modules

```
main.c      CLI + orchestration only
parser.c    Markdown → HTML (no I/O, no network, pure transformation)
server.c    HTTP serving (no Markdown, no templating, pure networking)
```

Each file has one job. `parser.c` has zero knowledge of HTTP. `server.c` has zero knowledge of Markdown. `main.c` connects them by calling their exposed functions. This is the module design pattern used in every production codebase.

### Two-Pass Build
```
Pass 1: first_pass()     scan all .md, extract titles → pages[] registry
Pass 2: build_page()     for each page:
                           parse Markdown
                           build_nav(pages[])    ← needs all titles
                           apply_template()
                           write .html
```
You can't generate `index.html`'s nav without knowing `about.html`'s title. Pass 1 collects all titles. Pass 2 uses the complete registry.

### File Watcher — `stat().st_mtime` Polling
```c
time_t newest = 0;
// scan all .md files in content/:
if (st.st_mtime > newest) newest = st.st_mtime;

// Every N seconds:
if (newest_mtime(content_dir) > last_change) {
    build_site(..., incremental=1);
    last_change = newest_mtime(content_dir);
}
```
`stat().st_mtime` is the last modification timestamp. Polling every N seconds and comparing detects changes without OS-level file events. This is how webpack `--watch` and nodemon work before using inotify/FSEvents.

### Incremental Build
```c
stat(source_md, &src_st);
stat(output_html, &dst_st);

if (dst_st.st_mtime > src_st.st_mtime)
    return 0;  // skip — output is newer than source
```
If the `.html` was modified after the `.md`, the page is up to date. In a 20-page site, only the one edited file gets rebuilt. Same mechanism as `make`.

### Embedded Server as a Library
```c
// server.h:
void server_run(const char *docroot, int port, int threads);

// main.c calls it directly:
build_site(content_dir, output_dir, ...);
server_run(output_dir, port, threads);  // blocks until Ctrl+C
```
`server.c` compiles as a module, not a standalone program. `main.c` calls `server_run()` as a function call. In watch mode, it runs in a background thread while the watcher polls in the foreground.

### Watch Mode — Server + Watcher in Parallel
```c
pthread_create(&srv_tid, NULL,
               (void*(*)(void*))server_run, output_dir);  // background

while (watch_running) {       // foreground
    sleep(poll_sec);
    if (changed) build_site(..., incremental=1);
}
```
Server and watcher run concurrently. The server is always available to browsers. When a file changes, the watcher rebuilds only the affected pages. Since the server serves static files, rebuilt pages are immediately available — no restart.

---

## Supported Markdown

`# h1` through `###### h6` with anchor IDs, `**bold**`, `*italic*`, `` `code` ``, `[link](url)`, `![img](src)`, `---` hr, ` ```lang ``` ` code blocks, `> blockquote`, `- list`, `1. ordered`, blank line paragraphs, HTML escaping.

## Template Placeholders

`{{content}}` `{{title}}` `{{site_name}}` `{{site_desc}}` `{{author}}` `{{date}}` `{{nav}}` `{{filename}}`

---

## Concepts Practiced

1. ✅ Multi-file C project — 4 modules with `.h` interfaces
2. ✅ Two-pass build — discovery then generation
3. ✅ Markdown parser — block + inline rules
4. ✅ `{{placeholder}}` template engine
5. ✅ `key = value` config file
6. ✅ Auto-navigation from page registry
7. ✅ Incremental builds — `st_mtime` comparison
8. ✅ File watcher — polling loop with mtime tracking
9. ✅ Embedded HTTP server — compiled as a module
10. ✅ Thread pool — `pthread_create` + `pthread_cond_t`
11. ✅ ETag caching — 304 Not Modified
12. ✅ Background server + foreground watcher in parallel
13. ✅ `opendir`/`readdir` for traversal
14. ✅ Asset directory copying with `copy_dir`
15. ✅ Scaffolding — `init` and `new` commands
16. ✅ Separation of concerns — parser / server / CLI as separate modules

---

## What's New vs Projects #15 and #16

| Feature | #15 (SSG) | #16 (Server) | #19 (Platform) |
|---|---|---|---|
| Build from Markdown | ✅ | — | ✅ |
| HTTP serving | — | ✅ | ✅ |
| File watcher | — | — | ✅ |
| Auto-rebuild on change | — | — | ✅ |
| `new` page scaffold | — | — | ✅ |
| Multi-module architecture | single file | single file | 4 modules |
| Server as library | — | standalone | embedded |
| Parallel watch + serve | — | — | ✅ |

---

## How to Push to GitHub

```bash
mkdir ~/projects/ssg-platform-c
cd ~/projects/ssg-platform-c
cp ~/Downloads/main.c parser.c parser.h server.c server.h README.md .

echo "ssg" > .gitignore
echo "content/" >> .gitignore
echo "public/" >> .gitignore

git init
git add main.c parser.c parser.h server.c server.h README.md .gitignore
git commit -m "Initial commit: SSG Platform in C (Hugo + Nginx mini version)"
git remote add origin https://github.com/yourusername/ssg-platform-c.git
git branch -M main
git push -u origin main
```

---

## Author

Built as part of a hands-on C programming learning series.  
Focus: system-level thinking, memory awareness, and real-world problem solving.