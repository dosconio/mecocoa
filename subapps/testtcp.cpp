#include "aaaaa.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <errno.h>
#include <cpp/System/Network/Layer/Application/HTTP.hpp>

static void PrintUsage() {
	printf("usage: testtcp [--reuse] [--nonblock] [--poll-accept] [--backlog n] [--accept-delay ms] [--accept-timeout ms] [--keepalive idle interval count] [--once] [--count n] [--sockopt] [--bind-ip ipv4] --listen [port]\n\r");
	printf("       testtcp [--repeat n] [--burst n] [--fill n] [--read-size n] [--write-size n] [--hold ms] [--hold-before-close ms] [--keepalive idle interval count] [--poll-after-recv] [--select-after-recv] [--shutdown-write] [--shutdown-read] [--shutdown-both] [--send-after-shutdown] [--write-after-eof] [--zero-io] [--sockopt] [--bind-ip ipv4] [--sockerr-twice] [--http] host port [payload]\n\r");
	printf("  listen: testtcp --listen 80\n\r");
	printf("  reuse:  testtcp --reuse --listen 80\n\r");
	printf("  nbacc:  testtcp --nonblock --listen 80\n\r");
	printf("  lpoll:  testtcp --poll-accept --listen 80\n\r");
	printf("  bklg:   testtcp --backlog 1 --listen 80\n\r");
	printf("  delay:  testtcp --backlog 1 --accept-delay 3000 --listen 80\n\r");
	printf("  atime:  testtcp --accept-timeout 3000 --listen 80 --count 3\n\r");
	printf("  bindip: testtcp --bind-ip 10.0.2.15 --listen 80\n\r");
	printf("  once:   testtcp --listen 80 --once\n\r");
	printf("  count:  testtcp --listen 80 --count 3\n\r");
	printf("  burst:  testtcp --burst 3 10.0.2.1 7777 hello\n\r");
	printf("  fill:   testtcp --fill 1500 10.0.2.1 7777\n\r");
	printf("  read:   testtcp --read-size 2 10.0.2.1 7777 hello\n\r");
	printf("  write:  testtcp --write-size 2 10.0.2.1 7777 hello\n\r");
	printf("  poll:   testtcp --poll-after-recv 10.0.2.1 7777 hello\n\r");
	printf("  select: testtcp --select-after-recv 10.0.2.1 7777 hello\n\r");
	printf("  sdown:  testtcp --shutdown-write 10.0.2.1 7777 hello\n\r");
	printf("  rdcls:  testtcp --shutdown-read 10.0.2.1 7777 hello\n\r");
	printf("  both:   testtcp --shutdown-both 10.0.2.1 7777 hello\n\r");
	printf("  eofwr:  testtcp --write-after-eof 10.0.2.1 7777 hello\n\r");
	printf("  zero:   testtcp --zero-io 10.0.2.1 7777 hello\n\r");
	printf("  opt:    testtcp --sockopt 10.0.2.1 7777 hello\n\r");
	printf("  nbconn: testtcp --nonblock-connect --poll-connect 10.0.2.1 7777 hello\n\r");
	printf("  timeo:  testtcp --rcvtimeo 1000 --sndtimeo 1000 10.0.2.1 7777 hello\n\r");
	printf("  keep:   testtcp --keepalive 30 1 3 10.0.2.1 7777 hello\n\r");
	printf("  bindc:  testtcp --bind-ip 10.0.2.41 10.0.2.1 7777 hello\n\r");
	printf("  client: testtcp 10.0.2.1 7777 hello\n\r");
	printf("  resolve:testtcp --resolve example.com\n\r");
	printf("  rcached:testtcp --resolve-twice example.com\n\r");
	printf("  gai:    testtcp --gai example.com 80\n\r");
	printf("  gaiany: testtcp --gai-any example.com http\n\r");
	printf("  gaican: testtcp --gai-canon example.com http\n\r");
	printf("  gaipsv: testtcp --gai-passive 80\n\r");
	printf("  gainum: testtcp --gai-numeric-host 10.0.2.1 7777\n\r");
	printf("  gainms: testtcp --gai-numeric-serv 10.0.2.1 7777\n\r");
	printf("  dns:    testtcp example.com 80 hello\n\r");
	printf("  http:   testtcp --http example.com 80\n\r");
	printf("  path:   testtcp --http --http-path / example.com 80\n\r");
	printf("  head:   testtcp --http-head --http-path / example.com 80\n\r");
	printf("  repeat: testtcp --repeat 3 10.0.2.1 7777 hello\n\r");
	printf("  rounds: testtcp --listen 80 --rounds 3\n\r");
	printf("  hold:   testtcp --hold 5000 10.0.2.1 7777 hello\n\r");
	printf("  hclose: testtcp --hold-before-close 5000 10.0.2.1 7777 hello\n\r");
	printf("  host:   nc -vz -w 1 10.0.2.15 80\n\r");
	printf("  data:   printf hello | nc -w 1 10.0.2.15 80\n\r");
}

static void PrintSocketAddress(const char* label, const struct sockaddr_in& address) {
	mcca_net_print_socket_address("testtcp", label, &address);
}

static bool SetReuseAddress(int fd) {
	int enable = 1;
	if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable)) < 0) return false;
	int value = 0;
	socklen_t length = sizeof(value);
	if (getsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &value, &length) < 0) return false;
	printf("testtcp: reuseaddr=%d\n\r", value);
	return value != 0;
}

static void PrintSocketOptions(int fd) {
	mcca_net_print_socket_options("testtcp", fd);
}

static void PrintSocketError(int fd, const char* label) {
	const int value = mcca_net_get_socket_error(fd);
	if (value >= 0) {
		printf("testtcp: %s=%d %s\n\r", label, value, mcca_net_socket_error_name(value));
	}
}

static int PrintConnectError(int fd, const char* label) {
	return mcca_net_print_connect_error("testtcp", fd, label);
}

static bool SetSocketTimeoutOption(int fd, int option_name, int timeout_ms, const char* label) {
	struct timeval timeout{};
	timeout.tv_sec = stduint(timeout_ms / 1000);
	timeout.tv_usec = stduint(timeout_ms % 1000) * 1000;
	if (setsockopt(fd, SOL_SOCKET, option_name, &timeout, sizeof(timeout)) < 0) return false;
	struct timeval check{};
	socklen_t length = sizeof(check);
	if (getsockopt(fd, SOL_SOCKET, option_name, &check, &length) < 0) return false;
	printf("testtcp: %s=%ums\n\r", label,
		(unsigned)mcca_net_timeval_milliseconds(&check));
	return true;
}

static bool SetKeepAliveOptions(int fd, int idle_seconds, int interval_seconds, int probe_count) {
	int enable = 1;
	if (setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &enable, sizeof(enable)) < 0 ||
		setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle_seconds, sizeof(idle_seconds)) < 0 ||
		setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval_seconds, sizeof(interval_seconds)) < 0 ||
		setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &probe_count, sizeof(probe_count)) < 0) return false;
	int enabled = 0;
	int idle = 0;
	int interval = 0;
	int count = 0;
	socklen_t length = sizeof(int);
	if (getsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &enabled, &length) < 0) return false;
	length = sizeof(int);
	if (getsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, &length) < 0) return false;
	length = sizeof(int);
	if (getsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, &length) < 0) return false;
	length = sizeof(int);
	if (getsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, &length) < 0) return false;
	printf("testtcp: keepalive=%d idle=%d interval=%d count=%d\n\r",
		enabled, idle, interval, count);
	return enabled && idle == idle_seconds && interval == interval_seconds && count == probe_count;
}

static int OpenTcpClientSocket(bool nonblock, bool show_sockopt, int receive_timeout, int send_timeout,
	bool bind_ip_set, uint32 bind_ip, int keepalive_idle, int keepalive_interval, int keepalive_count) {
	int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (fd < 0) {
		printf("testtcp: socket failed\n\r");
		return -1;
	}
	if (show_sockopt) PrintSocketOptions(fd);
	if (receive_timeout >= 0 && !SetSocketTimeoutOption(fd, SO_RCVTIMEO, receive_timeout, "rcvtimeo")) {
		printf("testtcp: rcvtimeo failed\n\r");
		close(fd);
		return -1;
	}
	if (send_timeout >= 0 && !SetSocketTimeoutOption(fd, SO_SNDTIMEO, send_timeout, "sndtimeo")) {
		printf("testtcp: sndtimeo failed\n\r");
		close(fd);
		return -1;
	}
	if (keepalive_idle >= 0 && !SetKeepAliveOptions(fd,
		keepalive_idle, keepalive_interval, keepalive_count)) {
		printf("testtcp: keepalive failed\n\r");
		close(fd);
		return -1;
	}
	if (bind_ip_set) {
		struct sockaddr_in local{};
		local.sin_family = AF_INET;
		local.sin_port = 0;
		local.sin_addr.s_addr = htonl(bind_ip);
		if (bind(fd, (const struct sockaddr*)&local, sizeof(local)) < 0) {
			printf("testtcp: bind failed\n\r");
			close(fd);
			return -1;
		}
	}
	if (nonblock) {
		const int flags = fcntl(fd, F_GETFL);
		if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
			printf("testtcp: nonblock failed\n\r");
			close(fd);
			return -1;
		}
		printf("testtcp: nonblock=1\n\r");
	}
	return fd;
}


#define TESTTCP_HTTP_POLL_MS 1U
#define TESTTCP_HTTP_MILLISECONDS_UNIT 1U

namespace {
	// User malloc_align takes a byte alignment; Malloc's interface takes its exponent.
	class HTTPHeap : public uni::trait::Malloc {
	public:
		void* allocate(stduint size, stduint alignment = 0, stduint boundary = 0) override {
			if (boundary || alignment >= sizeof(stduint) * 8) return nullptr;
			return malloc_align(size, stduint(1) << alignment);
		}
		bool deallocate(void* pointer, stduint size = 0) override { (void)size; free(pointer); return true; }
	};
	// Borrow an already connected descriptor; socket lifetime and close remain with testtcp.
	class HTTPSocketTransport : public uni::Network::TransportInterface {
		int fd_;
		stduint read_limit_, write_limit_;
		static stdsint Error() {
			using uni::Network::TransportError;
			if (errno == EAGAIN || errno == EINTR) return stdsint(TransportError::WouldBlock);
			if (errno == ETIMEDOUT) return stdsint(TransportError::TimedOut);
			if (errno == ECONNRESET) return stdsint(TransportError::ConnectionReset);
			return stdsint(TransportError::Failure);
		}
	public:
		bool eof = false;
		HTTPSocketTransport(int fd, stduint reads, stduint writes) : fd_(fd), read_limit_(reads), write_limit_(writes) {}
		uni::Network::TransportProtocol getProtocol() const override { return uni::Network::TransportProtocol::TCP; }
		uni::Network::NetworkInterface* getNetwork() const override { return nullptr; }
		stdsint Bind(const uni::Network::TransportEndpoint&) override { return stdsint(uni::Network::TransportError::NotSupported); }
		stdsint Connect(const uni::Network::TransportEndpoint&) override { return stdsint(uni::Network::TransportError::NotSupported); }
		stdsint Listen(stduint) override { return stdsint(uni::Network::TransportError::NotSupported); }
		stdsint Accept(uni::Network::TransportConnectionContext&) override { return stdsint(uni::Network::TransportError::NotSupported); }
		stdsint Control(stduint, void*) override { return stdsint(uni::Network::TransportError::NotSupported); }
		stdsint Send(const uni::Network::TransportPayloadContext& data) override {
			const stdsint count = write(fd_, data.payload, minof(data.payload_length, write_limit_));
			return count < 0 ? Error() : count;
		}
		stdsint Receive(uni::Network::TransportMutablePayloadContext& data) override {
			data.payload_length = 0;
			if (!data.capacity) return 0;
			const stdsint count = read(fd_, data.payload, minof(data.capacity, read_limit_));
			if (count < 0) return Error();
			data.payload_length = stduint(count); if (!count) eof = true;
			return count;
		}
	};
}

// TIME unit 1 is the existing monotonic millisecond syscall; extend native-word wrap without inventing elapsed time.
template<class AfterSend>
static bool RunHTTPClient(int fd, const char* host, uint16 port, const char* path, bool head, int read_size, int write_size,
	int receive_timeout, int send_timeout, AfterSend after_send, bool& saw_eof) {
	using namespace uni::Network;
	const int flags = fcntl(fd, F_GETFL);
	if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return false;
	HTTPHeap heap;
	HTTPSocketTransport transport(fd, stduint(read_size), stduint(write_size));
	HTTPObject http;
	char* buffer = (char*)heap.allocate(stduint(read_size) + 1, NETWORK_HTTP_BUFFER_ALIGNMENT_SHIFT);
	auto finish = [&](bool result) { heap.deallocate(buffer); return fcntl(fd, F_SETFL, flags) < 0 ? false : result; };
	if (!buffer) return finish(false);
	HTTPConfig_t config{}; config.role = HTTPRole::Client;
	if (receive_timeout > 0) {
		config.header_timeout_ms = uint64(receive_timeout);
		config.response_timeout_ms = uint64(receive_timeout) + uint64(send_timeout > 0 ? send_timeout : 0);
	}
	if (send_timeout > 0 && config.response_timeout_ms < uint64(send_timeout)) config.response_timeout_ms = uint64(send_timeout);
	if (!http.Initialize(transport, heap, config)) {
		printf("testtcp: HTTP initialization failed\n\r"); return finish(false);
	}
	HTTPRequestConfig_t request{}; request.host = host; request.path = path;
	request.method = head ? HTTPMethod::HEAD : HTTPMethod::GET;
	char* authority = nullptr;
	if (port != 80) {
		const stduint length = strlen(host);
		if (length > ~stduint(0) - 7) return finish(false);
		authority = (char*)heap.allocate(length + 7, NETWORK_HTTP_BUFFER_ALIGNMENT_SHIFT);
		if (!authority) return finish(false);
		const int count = snprintf(authority, length + 7, "%s:%u", host, unsigned(port));
		if (count < 0 || stduint(count) >= length + 7) { heap.deallocate(authority); return finish(false); }
		request.host = authority;
	}
	const bool begun = http.BeginRequest(request);
	if (authority) heap.deallocate(authority);
	if (!begun) {
		printf("testtcp: HTTP request rejected, error=%d\n\r", (int)http.getError()); return finish(false);
	}
	bool notified = false, printed = false;
	stduint total = 0;
	stduint previous = syscall(syscall_t::TIME, TESTTCP_HTTP_MILLISECONDS_UNIT, 0, 0);
	uint64 elapsed_ms = 0;
	while (http.getState() != HTTPState::Complete && http.getState() != HTTPState::Failed) {
		const stduint current = syscall(syscall_t::TIME, TESTTCP_HTTP_MILLISECONDS_UNIT, 0, 0);
		elapsed_ms += stduint(current - previous); previous = current;
		http.Poll(elapsed_ms);
		if (!notified && http.getState() != HTTPState::SendingRequest && http.getState() != HTTPState::Failed) {
			notified = true;
			if (!after_send()) return finish(false);
		}
		const auto* response = http.getResponse();
		if (response && !printed) {
			printed = true;
			printf("testtcp: http code=%u header=%u\n\r", (unsigned)response->status.status_code, (unsigned)response->header.header_length);
			if (response->has_content_length) printf("testtcp: http content-length=%u\n\r", (unsigned)response->content_length);
		}
		uni::Network::ApplicationMutablePayloadContext body{};
		body.payload = buffer; body.capacity = stduint(read_size);
		const stdsint received = http.Receive(body);
		if (received > 0) {
			buffer[received] = 0; total += stduint(received);
			printf("testtcp: recv %d body bytes: %s\n\r", (int)received, buffer);
		} else if (received < 0 && received != stdsint(TransportError::WouldBlock)) {
			printf("testtcp: http error=%d\n\r", (int)received); return finish(false);
		}
		if (http.getState() != HTTPState::Complete && http.getState() != HTTPState::Failed)
			poll(nullptr, 0, TESTTCP_HTTP_POLL_MS);
	}
	saw_eof = transport.eof;
	if (http.getState() == HTTPState::Failed) {
		printf("testtcp: http error=%d\n\r", (int)http.getError()); return finish(false);
	}
	printf("testtcp: http body=%u complete\n\r", (unsigned)total);
	return finish(true);
}

static stduint CollectAddrinfoIPv4(const char* host, uint16 port, struct in_addr* addresses, stduint capacity) {
	if (!host || !addresses || !capacity) return 0;
	char service[6] = {};
	snprintf(service, sizeof(service), "%u", (unsigned)port);
	struct addrinfo hints{};
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = IPPROTO_TCP;
	struct addrinfo* result = nullptr;
	if (getaddrinfo(host, service, &hints, &result) != 0) return 0;
	stduint count = 0;
	for (auto* item = result; item && count < capacity; item = item->ai_next) {
		if (!item->ai_addr || item->ai_addrlen < sizeof(struct sockaddr_in)) continue;
		const auto* ipv4 = (const struct sockaddr_in*)item->ai_addr;
		bool duplicate = false;
		for0(i, count) {
			if (addresses[i].s_addr == ipv4->sin_addr.s_addr) {
				duplicate = true;
				break;
			}
		}
		if (!duplicate) addresses[count++] = ipv4->sin_addr;
	}
	freeaddrinfo(result);
	return count;
}

static void PrintAddrinfoIPv4(const char* host) {
	struct in_addr addresses[4] = {};
	const stduint count = CollectAddrinfoIPv4(host, 80, addresses, numsof(addresses));
	if (!count) return;
	printf("testtcp: gai addresses=%u\n\r", (unsigned)count);
	for0(i, count) printf("testtcp: gai A%u=%s\n\r", (unsigned)i, inet_ntoa(addresses[i]));
}

static void PrintDnsIPv4Result(const char* host) {
	uni::Network::DNSIPv4Result result{};
	if (!mcca_net_resolve_ipv4_result(host, result)) return;
	if (!result.address_count) return;
	mcca_net_print_dns_result("testtcp", host);
	printf("testtcp: dns-result addresses=%u\n\r", (unsigned)result.address_count);
	for0(i, result.address_count) {
		struct in_addr address{};
		uint8* octet = reinterpret_cast<uint8*>(&address.s_addr);
		uni::Network::IPv4WriteAddress(octet, result.addresses[i]);
		printf("testtcp: dns-result A%u=%s\n\r", (unsigned)i, inet_ntoa(address));
	}
}

static void PrintDnsCnameTarget() {
	const char* cname = mcca_net_dns_cname_target();
	if (cname) printf("testtcp: dns cname-target=%s\n\r", cname);
}

static int PrintGetAddrInfo(const char* host, const char* service, int flags, int family) {
	struct addrinfo hints{};
	hints.ai_family = family;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = IPPROTO_TCP;
	hints.ai_flags = flags;
	struct addrinfo* result = nullptr;
	const int ret = getaddrinfo(host, service, &hints, &result);
	printf("testtcp: gai status=%d %s\n\r", ret, gai_strerror(ret));
	if (ret) return 1;
	mcca_net_print_addrinfo("testtcp", result);
	freeaddrinfo(result);
	return 0;
}

int main(int argc, char** argv) {
	if (argc >= 2 && (!StrCompare(argv[1], "-h") || !StrCompare(argv[1], "--help") ||
		!StrCompare(argv[1], "help"))) {
		PrintUsage();
		return 0;
	}

	bool listen_mode = false;
	bool reuse_address = false;
	bool nonblock = false;
	bool poll_accept = false;
	int accept_limit = 0;
	int listen_backlog = 4;
	int accept_delay = 0;
	int accept_timeout = -1;
	int repeat_count = 1;
	int burst_count = 1;
	int read_size = 512;
	int write_size = 512;
	int fill_length = 0;
	bool poll_after_recv = false;
	bool select_after_recv = false;
	bool poll_connect = false;
	bool nonblock_connect = false;
	bool show_sockopt = false;
	bool sockerr_twice = false;
	bool shutdown_write = false;
	bool shutdown_read = false;
	bool shutdown_both = false;
	bool send_after_shutdown = false;
	bool write_after_eof = false;
	bool zero_io = false;
	bool http_mode = false, http_head = false;
	bool resolve_only = false;
	bool resolve_twice = false;
	bool gai_mode = false;
	int gai_flags = 0;
	int gai_family = AF_INET;
	int serve_rounds = 0;
	int receive_timeout = -1;
	int send_timeout = -1;
	int keepalive_idle = -1;
	int keepalive_interval = -1;
	int keepalive_count = -1;
	int hold_time = 0;
	bool bind_ip_set = false;
	uint32 bind_ip = 0;
	const char* http_path = "/";
	const char* positional[3] = {};
	stduint positional_count = 0;
	for (int i = 1; i < argc; i++) {
		if (StrCompare(argv[i], "--listen") == 0) {
			listen_mode = true;
			continue;
		}
		if (StrCompare(argv[i], "--reuse") == 0) {
			reuse_address = true;
			continue;
		}
		if (StrCompare(argv[i], "--nonblock") == 0) {
			nonblock = true;
			continue;
		}
		if (StrCompare(argv[i], "--poll-accept") == 0) {
			poll_accept = true;
			continue;
		}
		if (StrCompare(argv[i], "--backlog") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			listen_backlog = atoi(argv[i]);
			if (listen_backlog <= 0) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (StrCompare(argv[i], "--accept-delay") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			accept_delay = atoi(argv[i]);
			if (accept_delay < 0) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (StrCompare(argv[i], "--accept-timeout") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			accept_timeout = atoi(argv[i]);
			if (accept_timeout < 0) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (StrCompare(argv[i], "--count") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			accept_limit = atoi(argv[i]);
			if (accept_limit <= 0) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (StrCompare(argv[i], "--once") == 0) {
			accept_limit = 1;
			continue;
		}
		if (StrCompare(argv[i], "--repeat") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			repeat_count = atoi(argv[i]);
			if (repeat_count <= 0) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (StrCompare(argv[i], "--burst") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			burst_count = atoi(argv[i]);
			if (burst_count <= 0) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (StrCompare(argv[i], "--fill") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			fill_length = atoi(argv[i]);
			if (fill_length <= 0 || fill_length > 4096) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (StrCompare(argv[i], "--read-size") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			read_size = atoi(argv[i]);
			if (read_size <= 0 || read_size > 512) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (StrCompare(argv[i], "--write-size") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			write_size = atoi(argv[i]);
			if (write_size <= 0 || write_size > 4096) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (StrCompare(argv[i], "--poll-after-recv") == 0) {
			poll_after_recv = true;
			continue;
		}
		if (StrCompare(argv[i], "--poll-connect") == 0) {
			poll_connect = true;
			continue;
		}
		if (StrCompare(argv[i], "--nonblock-connect") == 0) {
			nonblock_connect = true;
			nonblock = true;
			continue;
		}
		if (StrCompare(argv[i], "--select-after-recv") == 0) {
			select_after_recv = true;
			continue;
		}
		if (StrCompare(argv[i], "--rcvtimeo") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			receive_timeout = atoi(argv[i]);
			if (receive_timeout < 0) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (StrCompare(argv[i], "--sndtimeo") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			send_timeout = atoi(argv[i]);
			if (send_timeout < 0) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (StrCompare(argv[i], "--keepalive") == 0) {
			if (i + 3 >= argc) {
				PrintUsage();
				return 1;
			}
			keepalive_idle = atoi(argv[++i]);
			keepalive_interval = atoi(argv[++i]);
			keepalive_count = atoi(argv[++i]);
			if (keepalive_idle <= 0 || keepalive_interval <= 0 || keepalive_count <= 0) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (StrCompare(argv[i], "--sockopt") == 0) {
			show_sockopt = true;
			continue;
		}
		if (StrCompare(argv[i], "--bind-ip") == 0) {
			if (++i >= argc || !mcca_net_parse_ipv4_host(argv[i], &bind_ip)) {
				PrintUsage();
				return 1;
			}
			bind_ip_set = true;
			continue;
		}
		if (StrCompare(argv[i], "--hold") == 0 ||
			StrCompare(argv[i], "--hold-before-close") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			hold_time = atoi(argv[i]);
			if (hold_time < 0) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (StrCompare(argv[i], "--sockerr-twice") == 0) {
			sockerr_twice = true;
			show_sockopt = true;
			continue;
		}
		if (StrCompare(argv[i], "--shutdown-write") == 0) {
			shutdown_write = true;
			continue;
		}
		if (StrCompare(argv[i], "--shutdown-read") == 0) {
			shutdown_read = true;
			continue;
		}
		if (StrCompare(argv[i], "--shutdown-both") == 0) {
			shutdown_both = true;
			shutdown_read = true;
			shutdown_write = true;
			continue;
		}
		if (StrCompare(argv[i], "--send-after-shutdown") == 0) {
			send_after_shutdown = true;
			shutdown_write = true;
			continue;
		}
		if (StrCompare(argv[i], "--write-after-eof") == 0) {
			write_after_eof = true;
			show_sockopt = true;
			continue;
		}
		if (StrCompare(argv[i], "--zero-io") == 0) {
			zero_io = true;
			continue;
		}
		if (StrCompare(argv[i], "--http-head") == 0) {
			http_mode = true; http_head = true; continue;
		}
		if (StrCompare(argv[i], "--http") == 0) {
			http_mode = true;
			continue;
		}
		if (StrCompare(argv[i], "--resolve") == 0) {
			resolve_only = true;
			continue;
		}
		if (StrCompare(argv[i], "--resolve-twice") == 0) {
			resolve_only = true;
			resolve_twice = true;
			continue;
		}
		if (StrCompare(argv[i], "--gai") == 0) {
			gai_mode = true;
			continue;
		}
		if (StrCompare(argv[i], "--gai-any") == 0) {
			gai_mode = true;
			gai_family = AF_UNSPEC;
			continue;
		}
		if (StrCompare(argv[i], "--gai-canon") == 0) {
			gai_mode = true;
			gai_flags |= AI_CANONNAME;
			continue;
		}
		if (StrCompare(argv[i], "--gai-passive") == 0) {
			gai_mode = true;
			gai_flags |= AI_PASSIVE;
			continue;
		}
		if (StrCompare(argv[i], "--gai-numeric") == 0 ||
			StrCompare(argv[i], "--gai-numeric-host") == 0) {
			gai_mode = true;
			gai_flags |= AI_NUMERICHOST;
			continue;
		}
		if (StrCompare(argv[i], "--gai-numeric-serv") == 0) {
			gai_mode = true;
			gai_flags |= AI_NUMERICSERV;
			continue;
		}
		if (StrCompare(argv[i], "--http-path") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			http_mode = true;
			http_path = argv[i];
			continue;
		}
		if (StrCompare(argv[i], "--rounds") == 0) {
			if (++i >= argc) {
				PrintUsage();
				return 1;
			}
			serve_rounds = atoi(argv[i]);
			if (serve_rounds <= 0) {
				PrintUsage();
				return 1;
			}
			continue;
		}
		if (positional_count >= 3) {
			PrintUsage();
			return 1;
		}
		positional[positional_count++] = argv[i];
	}

	if (!listen_mode) {
		if (gai_mode) {
			if (reuse_address || nonblock || poll_accept || accept_limit ||
				listen_backlog != 4 || accept_delay || accept_timeout >= 0 ||
				repeat_count != 1 || burst_count != 1 || fill_length ||
				poll_after_recv || select_after_recv || poll_connect || nonblock_connect ||
				show_sockopt || sockerr_twice || shutdown_write || shutdown_read ||
				send_after_shutdown || write_after_eof || zero_io || http_mode || resolve_only ||
				serve_rounds || receive_timeout >= 0 || send_timeout >= 0 || hold_time ||
				bind_ip_set) {
				PrintUsage();
				return 1;
			}
			const char* host = nullptr;
			const char* service = nullptr;
			if (gai_flags & AI_PASSIVE) {
				if (positional_count != 1) {
					PrintUsage();
					return 1;
				}
				service = positional[0];
			}
			else {
				if (positional_count != 2) {
					PrintUsage();
					return 1;
				}
				host = positional[0];
				service = positional[1];
			}
			return PrintGetAddrInfo(host, service, gai_flags, gai_family);
		}
		if (resolve_only) {
			if (positional_count != 1 || reuse_address || nonblock || poll_accept || accept_limit ||
				listen_backlog != 4 || accept_delay || accept_timeout >= 0 ||
				repeat_count != 1 || burst_count != 1 ||
				fill_length || poll_after_recv || select_after_recv || poll_connect || nonblock_connect ||
				show_sockopt || sockerr_twice || shutdown_write || shutdown_read ||
				send_after_shutdown || write_after_eof || zero_io ||
				http_mode || serve_rounds || receive_timeout >= 0 || send_timeout >= 0 || hold_time ||
				bind_ip_set) {
				PrintUsage();
				return 1;
			}
			struct in_addr resolved{};
			const int resolve_count = resolve_twice ? 2 : 1;
			for (int i = 0; i < resolve_count; i++) {
				if (!mcca_net_resolve_ipv4(positional[0], &resolved)) {
					printf("testtcp: resolve failed: %s\n\r", mcca_net_dns_status());
					printf("testtcp: dns status-code=%d\n\r", mcca_net_dns_status_code());
					return 1;
				}
				printf("testtcp: resolve %d/%d target=%s ip=%s status=%s\n\r",
					i + 1, resolve_count, positional[0], inet_ntoa(resolved), mcca_net_dns_status());
				printf("testtcp: dns status-code=%d\n\r", mcca_net_dns_status_code());
				if (mcca_net_dns_ttl()) printf("testtcp: dns ttl=%u\n\r", (unsigned)mcca_net_dns_ttl());
				if (mcca_net_dns_answer_count()) {
					printf("testtcp: dns answers=%u\n\r", (unsigned)mcca_net_dns_answer_count());
				}
				if (mcca_net_dns_address_count() > 1) {
					printf("testtcp: dns addresses=%u\n\r", (unsigned)mcca_net_dns_address_count());
					for0(j, mcca_net_dns_address_count()) {
						struct in_addr item{};
						if (!mcca_net_dns_address(j, &item)) continue;
						printf("testtcp: dns A%u=%s\n\r", (unsigned)j, inet_ntoa(item));
					}
				}
				if (mcca_net_dns_cname_count() || mcca_net_dns_non_a_count()) {
					printf("testtcp: dns cname=%u non-a=%u\n\r",
						(unsigned)mcca_net_dns_cname_count(), (unsigned)mcca_net_dns_non_a_count());
				}
				PrintDnsCnameTarget();
				if (i == 0) {
					PrintDnsIPv4Result(positional[0]);
					PrintAddrinfoIPv4(positional[0]);
				}
			}
			return 0;
		}
		if (reuse_address || poll_accept || accept_limit || listen_backlog != 4 || accept_delay ||
			accept_timeout >= 0 || serve_rounds ||
			(fill_length ? positional_count != 2 : (http_mode ? positional_count != 2 : positional_count != 3))) {
			PrintUsage();
			return 1;
		}
		struct in_addr target_address{};
		uint16 target_port = 0;
		char* fill_payload = nullptr;
		const char* payload = fill_length || http_mode ? nullptr : positional[2];
		if (!mcca_net_parse_port(positional[1], &target_port)) {
			PrintUsage();
			return 1;
		}
		if (!mcca_net_resolve_ipv4(positional[0], &target_address)) {
			printf("testtcp: resolve failed: %s\n\r", mcca_net_dns_status());
			printf("testtcp: dns status-code=%d\n\r", mcca_net_dns_status_code());
			return 1;
		}
		printf("testtcp: target=%s ip=%s\n\r", positional[0], inet_ntoa(target_address));
		struct in_addr target_addresses[4] = {};
		stduint target_address_count = 0;
		target_address_count = CollectAddrinfoIPv4(positional[0], target_port,
			target_addresses, numsof(target_addresses));
		if (!target_address_count) {
			const stduint dns_address_count = mcca_net_dns_address_count();
			for0(i, dns_address_count) {
				if (target_address_count >= numsof(target_addresses)) break;
				struct in_addr address{};
				if (!mcca_net_dns_address(i, &address)) continue;
				bool duplicate = false;
				for0(j, target_address_count) {
					if (target_addresses[j].s_addr == address.s_addr) {
						duplicate = true;
						break;
					}
				}
				if (!duplicate) target_addresses[target_address_count++] = address;
			}
		}
		if (!target_address_count) target_addresses[target_address_count++] = target_address;
		if (target_address_count > 1) {
			printf("testtcp: dns addresses=%u\n\r", (unsigned)target_address_count);
		}
		if (fill_length) {
			fill_payload = (char*)malloc(stduint(fill_length) + 1);
			if (!fill_payload) {
				printf("testtcp: fill alloc failed\n\r");
				return 1;
			}
			for (int i = 0; i < fill_length; i++) fill_payload[i] = char('A' + (i % 26));
			fill_payload[fill_length] = 0;
			payload = fill_payload;
		}

		if (http_mode && burst_count != 1) {
			printf("testtcp: HTTP uses --repeat for separate connections; --burst is a raw TCP test\n\r");
			if (fill_payload) free(fill_payload);
			return 1;
		}
		for (int repeat = 0; repeat < repeat_count; repeat++) {
			if (repeat_count > 1) printf("testtcp: repeat %d/%d\n\r", repeat + 1, repeat_count);
			int fd = -1;
			bool connected = false;
			int connect_errors[4] = {};
			bool connect_error_valid[4] = {};
			for0(address_index, target_address_count) {
				fd = OpenTcpClientSocket(nonblock, show_sockopt, receive_timeout, send_timeout,
					bind_ip_set, bind_ip, keepalive_idle, keepalive_interval, keepalive_count);
				if (fd < 0) {
					if (fill_payload) free(fill_payload);
					return 1;
				}
				struct sockaddr_in target{};
				target.sin_family = AF_INET;
				target.sin_port = htons(target_port);
				target.sin_addr = target_addresses[address_index];
				if (target_address_count > 1) {
					printf("testtcp: connect try %u/%u ip=%s\n\r",
						(unsigned)(address_index + 1), (unsigned)target_address_count,
						inet_ntoa(target.sin_addr));
				}
				if (connect(fd, (const struct sockaddr*)&target, sizeof(target)) < 0) {
					const int error = nonblock_connect ? mcca_net_get_socket_error(fd) :
						PrintConnectError(fd, "connect-error");
					if (address_index < numsof(connect_errors)) {
						connect_errors[address_index] = error;
						connect_error_valid[address_index] = true;
					}
					if (!nonblock_connect &&
						!nonblock && !poll_connect && address_index + 1 < target_address_count) {
						printf("testtcp: connect failed ip=%s error=%d %s\n\r",
							inet_ntoa(target.sin_addr), error,
							mcca_net_socket_error_name(error));
						close(fd);
						fd = -1;
						continue;
					}
					if (!nonblock_connect) {
						printf("testtcp: connect failed\n\r");
						if (target_address_count > 1) {
							printf("testtcp: connect summary failed=%u\n\r", (unsigned)target_address_count);
							for0(i, target_address_count) {
								if (i >= numsof(connect_errors) || !connect_error_valid[i]) continue;
								printf("testtcp: connect summary A%u=%s error=%d %s\n\r",
									(unsigned)i, inet_ntoa(target_addresses[i]),
									connect_errors[i], mcca_net_socket_error_name(connect_errors[i]));
							}
						}
						if (sockerr_twice) PrintSocketError(fd, "connect-error-again");
						close(fd);
						if (fill_payload) free(fill_payload);
						return 1;
					}
					printf("testtcp: connect pending\n\r");
				}
				connected = true;
				break;
			}
			if (!connected || fd < 0) {
				printf("testtcp: connect failed\n\r");
				if (fd >= 0) {
					PrintConnectError(fd, "connect-error");
					close(fd);
				}
				if (fill_payload) free(fill_payload);
				return 1;
			}
			if (nonblock_connect || poll_connect) {
				struct pollfd connect_pfd{};
				connect_pfd.fd = fd;
				connect_pfd.events = POLLOUT;
				const int ready = poll(&connect_pfd, 1, 3500);
				printf("testtcp: connect poll=%d revents=%[16H]\n\r",
					ready, (stduint)connect_pfd.revents);
				PrintConnectError(fd, "connect-error");
				if (sockerr_twice) PrintSocketError(fd, "connect-error-again");
				if (ready <= 0 || !(connect_pfd.revents & POLLOUT)) {
					close(fd);
					if (fill_payload) free(fill_payload);
					return 1;
				}
			}
			mcca_net_print_socket_names("testtcp", fd, 1);
			if (show_sockopt) PrintSocketOptions(fd);
			if (sockerr_twice) PrintSocketOptions(fd);
			if (zero_io) {
				char zero_buffer = 0;
				const stdsint zero_write = write(fd, "", 0);
				const stdsint zero_read = read(fd, &zero_buffer, 0);
				printf("testtcp: zero-write=%d zero-read=%d\n\r",
					(int)zero_write, (int)zero_read);
			}
			bool saw_eof = false;
			if (http_mode) {
				auto after_send = [&]() -> bool {
					if (shutdown_both) {
						if (shutdown(fd, SHUT_RDWR) < 0) {
							printf("testtcp: shutdown both failed\n\r");
							return false;
						}
						printf("testtcp: shutdown both\n\r");
					}
					else if (shutdown_write) {
						if (shutdown(fd, SHUT_WR) < 0) {
							printf("testtcp: shutdown write failed\n\r");
							return false;
						}
						printf("testtcp: shutdown write\n\r");
					}
					if (send_after_shutdown) {
						const stdsint sent = write(fd, "X", 1);
						printf("testtcp: send-after-shutdown=%d\n\r", (int)sent);
						if (show_sockopt) PrintSocketOptions(fd);
						if (sockerr_twice) PrintSocketOptions(fd);
					}
					if (shutdown_read && !shutdown_both) {
						if (shutdown(fd, SHUT_RD) < 0) {
							printf("testtcp: shutdown read failed\n\r");
							return false;
						}
						printf("testtcp: shutdown read\n\r");
					}
					return true;
				};
				if (!RunHTTPClient(fd, positional[0], target_port, http_path, http_head, read_size, write_size,
					receive_timeout, send_timeout, after_send, saw_eof)) {
					close(fd);
					if (fill_payload) free(fill_payload);
					return 1;
				}
			} else {
				const size_t payload_length = strlen(payload);
				stduint sent_total = 0;
				for (int burst = 0; burst < burst_count; burst++) {
					if (burst_count > 1) printf("testtcp: burst %d/%d\n\r", burst + 1, burst_count);
					stduint payload_sent = 0;
					while (payload_sent < payload_length) {
						const stduint remaining = payload_length - payload_sent;
						const stduint chunk = remaining < stduint(write_size) ? remaining : stduint(write_size);
						const stdsint sent = write(fd, payload + payload_sent, chunk);
						if (sent < 0) {
							printf("testtcp: send failed errno=%d %s\n\r",
								errno, mcca_net_socket_error_name(errno));
							close(fd);
							if (fill_payload) free(fill_payload);
							return 1;
						}
						printf("testtcp: sent %d bytes\n\r", (int)sent);
						if (!sent) break;
						payload_sent += stduint(sent);
						sent_total += stduint(sent);
					}
				}
				if (shutdown_both) {
					if (shutdown(fd, SHUT_RDWR) < 0) {
						printf("testtcp: shutdown both failed\n\r");
						close(fd);
						if (fill_payload) free(fill_payload);
						return 1;
					}
					printf("testtcp: shutdown both\n\r");
				}
				else if (shutdown_write) {
					if (shutdown(fd, SHUT_WR) < 0) {
						printf("testtcp: shutdown write failed\n\r");
						close(fd);
						if (fill_payload) free(fill_payload);
						return 1;
					}
					printf("testtcp: shutdown write\n\r");
				}
				if (send_after_shutdown) {
					const stdsint sent = write(fd, "X", 1);
					printf("testtcp: send-after-shutdown=%d\n\r", (int)sent);
					if (show_sockopt) PrintSocketOptions(fd);
					if (sockerr_twice) PrintSocketOptions(fd);
				}
				if (shutdown_read && !shutdown_both) {
					if (shutdown(fd, SHUT_RD) < 0) {
						printf("testtcp: shutdown read failed\n\r");
						close(fd);
						if (fill_payload) free(fill_payload);
						return 1;
					}
					printf("testtcp: shutdown read\n\r");
				}
				char buffer[513] = {};
				stduint received_total = 0;
				while (received_total < sent_total) {
					struct pollfd read_pfd{};
					read_pfd.fd = fd;
					read_pfd.events = POLLIN;
					const int read_ready = receive_timeout > 0 ? 1 : poll(&read_pfd, 1, 2500);
					if (receive_timeout > 0) read_pfd.revents = POLLIN;
					if (read_ready < 0) {
						printf("testtcp: poll failed\n\r");
						close(fd);
						if (fill_payload) free(fill_payload);
						return 1;
					}
					if (read_ready == 0 || !(read_pfd.revents & POLLIN)) {
						if (read_ready > 0) {
							printf("testtcp: recv poll revents=%[16H]\n\r", (stduint)read_pfd.revents);
							PrintSocketError(fd, "recv-error");
						}
						printf("testtcp: no data received\n\r");
						break;
					}
					const stdsint received = read(fd, buffer, read_size);
					if (received < 0) {
						printf("testtcp: recv failed errno=%d %s\n\r",
							errno, mcca_net_socket_error_name(errno));
						PrintSocketError(fd, "recv-error");
						close(fd);
						if (fill_payload) free(fill_payload);
						return 1;
					}
					if (!received) {
						printf("testtcp: eof\n\r");
						saw_eof = true;
						break;
					}
					buffer[received] = 0;

					printf("testtcp: recv %d bytes: %s\n\r", (int)received, buffer);
					received_total += stduint(received);

				}

			}
			if (poll_after_recv) {
				struct pollfd pfd{};
				pfd.fd = fd;
				pfd.events = POLLIN | POLLOUT;
				const int ready = poll(&pfd, 1, 1000);
				if (ready < 0) {
					printf("testtcp: poll-after-recv failed\n\r");
					close(fd);
					if (fill_payload) free(fill_payload);
					return 1;
				}
				printf("testtcp: poll-after-recv=%d revents=%[16H]\n\r",
					ready, (stduint)pfd.revents);
			}
			if (select_after_recv) {
				fd_set readfds;
				fd_set writefds;
				fd_set exceptfds;
				FD_ZERO(&readfds);
				FD_ZERO(&writefds);
				FD_ZERO(&exceptfds);
				FD_SET(fd, &readfds);
				FD_SET(fd, &writefds);
				FD_SET(fd, &exceptfds);
				struct timeval timeout{};
				timeout.tv_sec = 1;
				timeout.tv_usec = 0;
				const int ready = select(fd + 1, &readfds, &writefds, &exceptfds, &timeout);
				if (ready < 0) {
					printf("testtcp: select-after-recv failed\n\r");
					close(fd);
					if (fill_payload) free(fill_payload);
					return 1;
				}
				printf("testtcp: select-after-recv=%d read=%d write=%d except=%d\n\r",
					ready, FD_ISSET(fd, &readfds) ? 1 : 0,
					FD_ISSET(fd, &writefds) ? 1 : 0,
					FD_ISSET(fd, &exceptfds) ? 1 : 0);
			}
			if (write_after_eof) {
				if (!saw_eof) {
					printf("testtcp: write-after-eof skipped\n\r");
				}
				else {
					const stdsint sent = write(fd, "E", 1);
					printf("testtcp: write-after-eof=%d\n\r", (int)sent);
					PrintSocketOptions(fd);
					if (sockerr_twice) PrintSocketOptions(fd);
				}
			}
			if (hold_time > 0) {
				printf("testtcp: hold=%dms\n\r", hold_time);
				poll(nullptr, 0, hold_time);
			}
			if (close(fd) < 0) {
				printf("testtcp: close failed\n\r");
				if (fill_payload) free(fill_payload);
				return 1;
			}
			printf("testtcp: closed\n\r");
		}
		if (fill_payload) free(fill_payload);
		return 0;
	}

	if (repeat_count != 1 || burst_count != 1 || fill_length || poll_after_recv || select_after_recv ||
		poll_connect || nonblock_connect || http_mode || resolve_only || gai_mode ||
		write_after_eof || zero_io || positional_count > 1) {
		PrintUsage();
		return 1;
	}
	uint16 port = 80;
	if (positional_count && !mcca_net_parse_port(positional[0], &port)) {
		PrintUsage();
		return 1;
	}

	int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (fd < 0) {
		printf("testtcp: socket failed\n\r");
		return 1;
	}
	if (show_sockopt) PrintSocketOptions(fd);
	if (receive_timeout >= 0 && !SetSocketTimeoutOption(fd, SO_RCVTIMEO, receive_timeout, "rcvtimeo")) {
		printf("testtcp: rcvtimeo failed\n\r");
		close(fd);
		return 1;
	}
	if (send_timeout >= 0 && !SetSocketTimeoutOption(fd, SO_SNDTIMEO, send_timeout, "sndtimeo")) {
		printf("testtcp: sndtimeo failed\n\r");
		close(fd);
		return 1;
	}
	if (keepalive_idle >= 0 && !SetKeepAliveOptions(fd,
		keepalive_idle, keepalive_interval, keepalive_count)) {
		printf("testtcp: keepalive failed\n\r");
		close(fd);
		return 1;
	}
	if (reuse_address && !SetReuseAddress(fd)) {
		printf("testtcp: reuseaddr failed\n\r");
		close(fd);
		return 1;
	}
	if (nonblock) {
		const int flags = fcntl(fd, F_GETFL);
		if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
			printf("testtcp: nonblock failed\n\r");
			close(fd);
			return 1;
		}
		printf("testtcp: nonblock=1\n\r");
	}

	struct sockaddr_in local{};
	local.sin_family = AF_INET;
	local.sin_port = htons((uint16)port);
	local.sin_addr.s_addr = bind_ip_set ? htonl(bind_ip) : 0;
	if (bind(fd, (const struct sockaddr*)&local, sizeof(local)) < 0) {
		printf("testtcp: bind failed\n\r");
		close(fd);
		return 1;
	}
	if (listen(fd, listen_backlog) < 0) {
		printf("testtcp: listen failed\n\r");
		close(fd);
		return 1;
	}

	struct sockaddr_in bound{};
	socklen_t bound_length = sizeof(bound);
	if (getsockname(fd, (struct sockaddr*)&bound, &bound_length) == 0) {
		PrintSocketAddress("local", bound);
	}
	if (show_sockopt) {
		struct sockaddr_in listen_peer{};
		socklen_t listen_peer_length = sizeof(listen_peer);
		if (getpeername(fd, (struct sockaddr*)&listen_peer, &listen_peer_length) < 0) {
			printf("testtcp: listen peer=none\n\r");
		}
	}
	printf("testtcp: listening backlog=%d\n\r", listen_backlog);
	if (accept_delay > 0) {
		printf("testtcp: accept delay=%dms\n\r", accept_delay);
		poll(nullptr, 0, accept_delay);
	}
	if (accept_limit == 0) accept_limit = 1;
	int accepted_total = 0;
	for (;;) {
		if (poll_accept || accept_timeout >= 0) {
			struct pollfd listen_pfd{};
			listen_pfd.fd = fd;
			listen_pfd.events = POLLIN;
			const int listen_ready = poll(&listen_pfd, 1, poll_accept ? 3000 : accept_timeout);
			if (listen_ready < 0) {
				printf("testtcp: listen poll failed\n\r");
				close(fd);
				return 1;
			}
			printf("testtcp: listen poll=%d revents=%[16H]\n\r",
				listen_ready, (stduint)listen_pfd.revents);
			if (listen_ready == 0) {
				if (accept_timeout >= 0) {
					printf("testtcp: accept timeout\n\r");
					break;
				}
				if (nonblock) {
					printf("testtcp: accept would block\n\r");
					break;
				}
				continue;
			}
		}
		struct sockaddr_in peer{};
		socklen_t peer_length = sizeof(peer);
		const int client = accept(fd, (struct sockaddr*)&peer, &peer_length);
		if (client < 0) {
			if (nonblock) {
				printf("testtcp: accept would block\n\r");
				break;
			}
			printf("testtcp: accept failed\n\r");
			return 1;
		}
		accepted_total++;
		PrintSocketAddress("accepted", peer);
		struct pollfd pfd{};
		pfd.fd = client;
		pfd.events = POLLIN;
		const int ready = poll(&pfd, 1, 3000);
		if (ready < 0) {
			printf("testtcp: poll failed\n\r");
			close(client);
			return 1;
		}
		if (ready > 0 && (pfd.revents & POLLIN)) {
			char buffer[513] = {};
			int served_rounds = 0;
			for (;;) {
				const stdsint received = recv(client, buffer, read_size, 0);
				if (received < 0) {
					printf("testtcp: recv failed\n\r");
					PrintSocketError(client, "recv-error");
					close(client);
					return 1;
				}
				if (received == 0) {
					printf("testtcp: eof\n\r");
					break;
				}
				buffer[received] = 0;
				printf("testtcp: recv %d bytes: %s\n\r", (int)received, buffer);
				stduint sent_total = 0;
				while (sent_total < stduint(received)) {
					const stduint remaining = stduint(received) - sent_total;
					const stduint chunk = remaining < stduint(write_size) ? remaining : stduint(write_size);
					const stdsint sent = write(client, buffer + sent_total, chunk);
					if (sent < 0) {
						printf("testtcp: send failed\n\r");
						close(client);
						return 1;
					}
					printf("testtcp: sent %d bytes\n\r", (int)sent);
					if (!sent) break;
					sent_total += stduint(sent);
				}
				served_rounds++;
				if (serve_rounds > 0 && served_rounds >= serve_rounds) {
					printf("testtcp: rounds=%d\n\r", served_rounds);
					break;
				}
				pfd.revents = 0;
				const int close_ready = poll(&pfd, 1, 3000);
				if (close_ready < 0) {
					printf("testtcp: eof poll failed\n\r");
					close(client);
					return 1;
				}
				printf("testtcp: eof poll=%d revents=%[16H]\n\r",
					close_ready, (stduint)pfd.revents);
				if (!close_ready || !(pfd.revents & POLLIN)) {
					if (serve_rounds > 0) {
						printf("testtcp: wait next round %d/%d\n\r", served_rounds, serve_rounds);
						continue;
					}
					printf("testtcp: eof wait timeout\n\r");
					break;
				}
			}
		}
		else {
			printf("testtcp: no data revents=%[16H]\n\r", (stduint)pfd.revents);
			PrintSocketError(client, "recv-error");
		}
		if (hold_time > 0) {
			printf("testtcp: hold=%dms\n\r", hold_time);
			poll(nullptr, 0, hold_time);
		}
		close(client);
		printf("testtcp: closed\n\r");
		if (accept_limit > 0 && accepted_total >= accept_limit) break;
	}
	close(fd);
	return 0;
}
