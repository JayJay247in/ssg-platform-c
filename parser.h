/*
 * parser.h — Markdown → HTML parser interface
 * SSG Platform (C Project #19)
 */
#ifndef PARSER_H
#define PARSER_H

#define PARSER_MAX   (1024 * 128)   /* 128 KB max page content */

/*
 * Parse a Markdown string into HTML.
 * title_out receives the first # heading (max 255 chars).
 * html_out must be pre-allocated to at least PARSER_MAX bytes.
 */
void md_to_html(const char *md_src,
                char       *html_out,
                int         html_size,
                char       *title_out);

/*
 * Apply a template file to HTML content.
 * Replaces: {{content}} {{title}} {{site_name}} {{author}}
 *           {{date}} {{nav}} {{filename}}
 * output must be pre-allocated to at least PARSER_MAX * 4 bytes.
 */
void apply_template(const char *tmpl_path,
                    const char *content,
                    const char *page_title,
                    const char *slug,
                    const char *nav,
                    char       *output,
                    int         out_size);

#endif /* PARSER_H */