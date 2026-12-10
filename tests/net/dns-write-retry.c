#define mbedtls_ssl_write test_ssl_write
#define main vdns_main
#include "../../core/net/vdns.c"
#undef main
#include <assert.h>

static const unsigned char *original;
static size_t original_length;
static int calls;
int test_ssl_write(mbedtls_ssl_context *ctx, const unsigned char *data, size_t len)
{
	(void)ctx;
	calls++;
	if (calls == 1) {
		original = data;
		original_length = len;
		return MBEDTLS_ERR_SSL_WANT_WRITE;
	}
	assert(data == original && len == original_length);
	return (int)len;
}

int main(void)
{
	memset(pend, 0, sizeof pend);
	up_state = UP_READY;
	pend[0].used = 1;
	pend[0].qend = 12;
	pend[0].up_id = 42;
	up_send_pending();
	assert(calls == 1 && write_events == POLLOUT && !pend[0].sent);
	up_send_pending();
	assert(calls == 1);
	write_events = 0;
	up_send_pending();
	assert(calls == 2 && pend[0].sent && !up_outlen);
	puts("DNS TLS write waits for readiness and retries the same bytes");
	return 0;
}
