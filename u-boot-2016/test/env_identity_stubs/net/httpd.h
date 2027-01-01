#ifndef _HOSTTEST_HTTPD_H
#define _HOSTTEST_HTTPD_H
#include <common.h>

#define MAX_HTTP_FORM_VALUE_ITEMS 8

enum httpd_request_method { HTTP_GET, HTTP_POST };
enum httpd_uri_handler_status { HTTP_CB_NEW, HTTP_CB_RESPONDING, HTTP_CB_CLOSED };
enum httpd_response_status { HTTP_RESP_NONE, HTTP_RESP_STD };

struct httpd_instance { int dummy; };
struct httpd_form_value {
	const char *name;
	const char *data;
	const char *filename;
	size_t size;
};
struct httpd_form_values {
	u32 count;
	struct httpd_form_value values[MAX_HTTP_FORM_VALUE_ITEMS];
};
struct httpd_request {
	enum httpd_request_method method;
	struct httpd_form_values form;
};
struct http_response_info {
	u32 code;
	const char *content_type;
	int connection_close;
};
struct httpd_response {
	enum httpd_response_status status;
	struct http_response_info info;
	const char *data;
	u32 size;
	void *session_data;
};

typedef void (*httpd_uri_handler_cb)(enum httpd_uri_handler_status,
	struct httpd_request *, struct httpd_response *);

int httpd_register_uri_handler(struct httpd_instance *inst, const char *uri,
	httpd_uri_handler_cb cb, void *reserved);
struct httpd_form_value *httpd_request_find_value(struct httpd_request *request,
	const char *name);
#endif
