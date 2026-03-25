/*
 * server.h — Embedded HTTP server interface
 * SSG Platform (C Project #19)
 */
#ifndef SERVER_H
#define SERVER_H

/* Start the HTTP server. Blocks until Ctrl+C.
 * docroot: directory to serve files from
 * port:    TCP port to listen on
 * threads: number of worker threads
 */
void server_run(const char *docroot, int port, int threads);

#endif /* SERVER_H */