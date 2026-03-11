/* SPDX-License-Identifier: BSD-3-Clause */

#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <endian.h>
#include <errno.h>

#include "protocol/components.h"
#include "utils.h"

#define DISPATCHER_CONNECT_PIPE ".dispatcher/connection_req_pipe"
#define DISPATCHER_INSTALL_PIPE ".dispatcher/install_req_pipe"
#define PIPES_DIR ".pipes/"

// global counter for generating unique client ids
static int client_counter = 0;
// mutex protecting concurrent access to the counter
static pthread_mutex_t counter_lock = PTHREAD_MUTEX_INITIALIZER;

// node in the linked list of registered services
struct ServiceNode {
	char *access_path;        // access path of the service, e.g. /calculator
	char *call_pipe_name;     // FIFO name for calls to the service
	char *return_pipe_name;   // FIFO name for results from the service
	int call_fd;              // file descriptor kept open for writing to the service
	int return_fd;            // file descriptor kept open for reading from the service
	pthread_mutex_t lock;     // mutex so only one client uses the service at a time
	struct ServiceNode *next; // pointer to next node in the list
};

// head of the service list
struct ServiceNode *services_head = NULL;
// mutex protecting the service list
pthread_mutex_t services_lock = PTHREAD_MUTEX_INITIALIZER;

// create dispatcher directories and main FIFOs
void create_dispatcher_pipes(void)
{
	// ensure .dispatcher directory exists
	if (access(".dispatcher", F_OK) != 0) {
		// create directory if it does not exist
		mkdir(".dispatcher", 0777);
	}
	// ensure .pipes directory exists
	if (access(".pipes", F_OK) != 0) {
		// create directory if it does not exist
		mkdir(".pipes", 0777);
	}

	// create FIFO for connection requests from clients
	create_fifo(DISPATCHER_CONNECT_PIPE);
	// create FIFO for installation requests from services
	create_fifo(DISPATCHER_INSTALL_PIPE);
}

// register a new service in the list of available services
// ap = access path, cpn = call pipe name, rpn = return pipe name
void register_service(const char *ap, const char *cpn, const char *rpn)
{
	// lock the service list for thread safety
	pthread_mutex_lock(&services_lock);
	
	// allocate memory for a new service node
	struct ServiceNode *node = malloc(sizeof(struct ServiceNode)); 
	// copy access path
	node->access_path = strdup(ap);
	// copy FIFO name for calls
	node->call_pipe_name = strdup(cpn);
	// copy FIFO name for results
	node->return_pipe_name = strdup(rpn);
	
	// open call FIFO for writing and keep it open for the lifetime of the service
	node->call_fd = open_fifo(node->call_pipe_name, O_WRONLY);
	
	// open return FIFO for reading and keep it open for the lifetime of the service
	node->return_fd = open_fifo(node->return_pipe_name, O_RDONLY);
	
	// initialize mutex used to serialize access to this service
	pthread_mutex_init(&node->lock, NULL);
	
	// insert node at the head of the list
	node->next = services_head;
	services_head = node;
	
	// release service list lock
	pthread_mutex_unlock(&services_lock);
	
	// log successful registration
	printf("Am inregistrat serviciul: AP=%s -> Call=%s, Return=%s\n", ap, cpn, rpn);
	fflush(stdout);
}

// find a service by access path in the service list
struct ServiceNode *find_service(const char *ap)
{
	// lock the service list
	pthread_mutex_lock(&services_lock);
	
	// start from the head of the list
	struct ServiceNode *curr = services_head;
	
	// iterate through the linked list
	while (curr) {
		// compare current access path with the requested one
		if (strcmp(curr->access_path, ap) == 0) {
			// found: release lock and return the node
			pthread_mutex_unlock(&services_lock);
			return curr;
		}
		// move to next node
		curr = curr->next;
	}
	
	// not found: release lock
	pthread_mutex_unlock(&services_lock);
	return NULL;
}

// thread that processes installation requests from services
void *handle_install_requests(void *arg)
{
	(void)arg;
	
	// open installation FIFO for reading
	int fd = open_fifo(DISPATCHER_INSTALL_PIPE, O_RDONLY);
	if (fd < 0) {
		perror("Error opening install FIFO");
		return NULL;
	}

	// infinite loop processing install requests
	while (1) {
		// read installation request header
		struct InstallRequestHeader req_header;
		ssize_t bytes = read_exact(fd, &req_header, sizeof(req_header));
		
		// if FIFO was closed (EOF) or error occurred
		if (bytes <= 0) {
			// close current FIFO
			close(fd);
			// reopen FIFO to wait for new connections
			fd = open_fifo(DISPATCHER_INSTALL_PIPE, O_RDONLY);
			if (fd < 0) break;
			continue;
		}

		// extract installation FIFO name length from header
		uint16_t ipn_len = be16toh(req_header.m_IpnLen);
		// allocate buffer for installation FIFO name
		char *ipn = malloc(ipn_len + 1);
		// read installation FIFO name
		if (read_exact(fd, ipn, ipn_len) != (ssize_t)ipn_len) {
			free(ipn); continue;
		}
		// null-terminate the name
		ipn[ipn_len] = '\0';

		// create installation FIFO
		create_fifo(ipn);
		// open installation FIFO for reading
		int ip_fd = open_fifo(ipn, O_RDONLY);
		if (ip_fd < 0) {
			perror("Error opening service install FIFO");
			free(ipn);
			continue;
		}

		// read actual installation header
		struct InstallHeader install_header;
		if (read_exact(ip_fd, &install_header, sizeof(install_header)) != sizeof(install_header)) {
			close(ip_fd); free(ipn); continue;
		}

		// extract field lengths from header
		uint8_t ver_len = install_header.m_VersionLen;
		uint16_t cpn_len = be16toh(install_header.m_CpnLen);
		uint16_t rpn_len = be16toh(install_header.m_RpnLen);
		uint16_t ap_len = be16toh(install_header.m_ApLen);

		// allocate buffers for all fields
		char *ver = malloc(ver_len + 1);
		char *cpn = malloc(cpn_len + 1);
		char *rpn = malloc(rpn_len + 1);
		char *ap = malloc(ap_len + 1);

		// read service version
		read_exact(ip_fd, ver, ver_len); ver[ver_len] = '\0';
		// read call FIFO name
		read_exact(ip_fd, cpn, cpn_len); cpn[cpn_len] = '\0';
		// read return FIFO name
		read_exact(ip_fd, rpn, rpn_len); rpn[rpn_len] = '\0';
		// read service access path
		read_exact(ip_fd, ap, ap_len); ap[ap_len] = '\0';

		// create FIFO for calls
		create_fifo(cpn);
		// create FIFO for results
		create_fifo(rpn);
		// register the service in the service list
		register_service(ap, cpn, rpn);

		// free allocated buffers
		free(ver); free(cpn); free(rpn); free(ap);
		// close installation FIFO
		close(ip_fd);
		// free installation FIFO name
		free(ipn);
	}
	
	// close main installation FIFO
	close(fd);
	return NULL;
}

// data needed by the bridge thread
struct BridgeInfo {
	char *client_call_pipe;      // FIFO where client sends requests
	char *client_return_pipe;    // FIFO where client receives responses
	struct ServiceNode *service; // target service for this client
};

// thread that forwards requests/responses between a client and a service
void *client_service_bridge(void *arg) {
	struct BridgeInfo *info = (struct BridgeInfo *)arg;
	struct ServiceNode *service = info->service;
	
	// open client FIFO for reading requests
	int client_in = open_fifo(info->client_call_pipe, O_RDONLY);
	// open client FIFO for writing responses
	int client_out = open_fifo(info->client_return_pipe, O_WRONLY);

	// check that both client FIFOs were opened successfully
	if (client_in < 0 || client_out < 0) {
		perror("Error opening client FIFOs in bridge");
			if (client_in >= 0) close(client_in);
			if (client_out >= 0) close(client_out);
			if (info->client_call_pipe) { unlink(info->client_call_pipe); free(info->client_call_pipe); }
			if (info->client_return_pipe) { unlink(info->client_return_pipe); free(info->client_return_pipe); }
			free(info);
			return NULL;
		goto cleanup;
	}

	// infinite loop for bidirectional forwarding
	while (1) {
		// step 1: read request from client
		
		// read request header
		struct CallingHeader call_header;
		ssize_t bytes = read_exact(client_in, &call_header, sizeof(call_header));
		// client closed connection (EOF)
		if (bytes <= 0) break;

		// extract information from the header
		uint8_t fn_len = call_header.m_FnLen;                     // function name length
		uint8_t args_cnt = call_header.m_ArgsCnt;                 // number of arguments
		uint32_t args_len = be32toh(call_header.m_ArgumentsLen);  // total length of argument data
		
		// compute total payload length:
		// function name + argument sizes (4 bytes * args_cnt) + argument data
		size_t total_len = fn_len + 4 * args_cnt + args_len;
		char *payload = malloc(total_len);
		
		// read the full request payload
		if (read_exact(client_in, payload, total_len) != (ssize_t)total_len) {
			free(payload); break;
		}

		// step 2: forward request to the service atomically
		
		// lock service so only one client interacts with it at a time
		// this prevents race conditions and interleaved messages
		pthread_mutex_lock(&service->lock);
		
		// write header to the service
		write_exact(service->call_fd, &call_header, sizeof(call_header));
		// write payload to the service
		write_exact(service->call_fd, payload, total_len);
		// free request payload
		free(payload);

		// step 3: read response from the service
		
		// read response header
		struct CallingHeader ret_header;
		if (read_exact(service->return_fd, &ret_header, sizeof(ret_header)) != sizeof(ret_header)) {
			// release service lock on error
			pthread_mutex_unlock(&service->lock);
			break;
		}

		// extract response header information
		uint8_t ret_fn_len = ret_header.m_FnLen;
		uint8_t ret_args_cnt = ret_header.m_ArgsCnt;
		uint32_t ret_args_len = be32toh(ret_header.m_ArgumentsLen);
		
		// compute total response payload length:
		// function name + argument size (4 bytes) + result data
		size_t ret_total_len = ret_fn_len + 4 * ret_args_cnt + ret_args_len;
		char *ret_payload = malloc(ret_total_len);
		
		// read response payload
		if (read_exact(service->return_fd, ret_payload, ret_total_len) != (ssize_t)ret_total_len) {
			free(ret_payload);
			// release service lock on error
			pthread_mutex_unlock(&service->lock);
			break;
		}

		// release service lock; service is again available for other clients
		pthread_mutex_unlock(&service->lock);

		// step 4: forward response back to the client
		
		// write response header to client
		write_exact(client_out, &ret_header, sizeof(ret_header));
		// write response payload to client
		write_exact(client_out, ret_payload, ret_total_len);
		// free response payload
		free(ret_payload);
	}

cleanup:
	// cleanup: close and remove client resources
	
	// close client FIFOs
	if (client_in >= 0) close(client_in);
	if (client_out >= 0) close(client_out);
	
	// unlink client FIFOs from filesystem and free their names
	if (info->client_call_pipe) { 
		unlink(info->client_call_pipe); 
		free(info->client_call_pipe); 
	}
	if (info->client_return_pipe) { 
		unlink(info->client_return_pipe); 
		free(info->client_return_pipe); 
	}
	
	// free bridge info structure
	free(info);
	return NULL;
}

// connection request data passed to the processing thread
struct ConnectionInfo {
	char *rpn; // response pipe name where dispatcher sends connection reply
	char *ap;  // access path of the requested service
};

// thread that processes a single connection request from a client
void *process_connection(void *arg) {
	struct ConnectionInfo *info = (struct ConnectionInfo *)arg;
	// extract response FIFO name
	char *rpn = info->rpn;
	// extract access path of the requested service
	char *ap = info->ap;
	// free container structure; we only keep the pointers
	free(info);

	// step 1: look up service with retries
	
	struct ServiceNode *service = NULL;
	// try to find service up to 50 times
	// reason: service may not be registered yet
	for (int i = 0; i < 50; i++) {
		service = find_service(ap);
		// stop retry loop once service is found
		if (service) break;
		// wait 100ms before next attempt (up to ~5 seconds total)
		usleep(100000); 
	}

	// step 2: open response FIFO
	
	// create response FIFO
	create_fifo(rpn);
	// open response FIFO for writing
	int resp_fd = open_fifo(rpn, O_WRONLY);
	if (resp_fd < 0) {
		perror("Error opening response FIFO");
		free(rpn); free(ap);
		return NULL;
	}

	// step 3: if service exists, complete connection
	
	if (service) {
		// protocol version
		const char *version = "1.0";
		
		// generate unique id for this client
		pthread_mutex_lock(&counter_lock);
		int id = client_counter++;
		pthread_mutex_unlock(&counter_lock);

		// generate unique FIFO names for this client's bridge
		char client_call_pipe[256];
		char client_return_pipe[256];
		snprintf(client_call_pipe, sizeof(client_call_pipe), ".pipes/bridge_call_%d", id);
		snprintf(client_return_pipe, sizeof(client_return_pipe), ".pipes/bridge_ret_%d", id);

		// create bridge FIFOs for this client
		create_fifo(client_call_pipe);
		create_fifo(client_return_pipe);

		// prepare connection response header
		struct ConnectHeader resp_header;
		resp_header.m_VersionLen = strlen(version);
		resp_header.m_CpnLen = htobe32(strlen(client_call_pipe));   // convert to big endian
		resp_header.m_RpnLen = htobe32(strlen(client_return_pipe)); // convert to big endian

		// send response header to client
		write_exact(resp_fd, &resp_header, sizeof(resp_header));
		// send protocol version
		write_exact(resp_fd, version, strlen(version));
		// send call FIFO name (client will write here)
		write_exact(resp_fd, client_call_pipe, strlen(client_call_pipe));
		// send return FIFO name (client will read here)
		write_exact(resp_fd, client_return_pipe, strlen(client_return_pipe));

		// step 4: spawn bridge thread
		
		// prepare bridge thread information
		struct BridgeInfo *bridge_info = malloc(sizeof(struct BridgeInfo));
		bridge_info->client_call_pipe = strdup(client_call_pipe);
		bridge_info->client_return_pipe = strdup(client_return_pipe);
		bridge_info->service = service;

		// create bridge thread between client and service
		pthread_t bridge_thread;
		if (pthread_create(&bridge_thread, NULL, client_service_bridge, bridge_info) != 0) {
			perror("Error creating bridge thread");
			// cleanup on error
			free(bridge_info->client_call_pipe);
			free(bridge_info->client_return_pipe);
			free(bridge_info);
		} else {
			// detach thread; it will clean itself up on exit
			pthread_detach(bridge_thread);
		}

	} else {
		// service was not found after all retries
		printf("Nu am gasit serviciul pentru AP=%s\n", ap);
		fflush(stdout);
	}

	// step 5: cleanup
	
	// close response FIFO
	close(resp_fd);
	// unlink response FIFO from filesystem
	unlink(rpn);
	// free allocated strings
	free(rpn);
	free(ap);
	return NULL;
}

// thread that processes connection requests from clients
void *handle_connect_requests(void *arg)
{
	(void)arg;
	
	// open connection FIFO for reading
	int fd = open_fifo(DISPATCHER_CONNECT_PIPE, O_RDONLY);
	if (fd < 0) {
		perror("Error opening connection FIFO");
		return NULL;
	}

	// infinite loop processing client connection requests
	while (1) {
		// read connection request header
		struct ConnectionRequestHeader req_header;
		ssize_t bytes = read_exact(fd, &req_header, sizeof(req_header));
		
		// if FIFO was closed (EOF) or error occurred
		if (bytes <= 0) {
			// close current FIFO
			close(fd);
			// reopen FIFO to wait for new connections
			fd = open_fifo(DISPATCHER_CONNECT_PIPE, O_RDONLY);
			if (fd < 0) break;
			continue;
		}

		// extract field lengths from header
		uint32_t rpn_len = be32toh(req_header.m_RpnLen); // response FIFO name length
		uint32_t ap_len = be32toh(req_header.m_ApLen);   // access path length

		// allocate buffers for both fields
		char *rpn = malloc(rpn_len + 1);
		char *ap = malloc(ap_len + 1);

		// read response FIFO name
		if (read_exact(fd, rpn, rpn_len) != (ssize_t)rpn_len) {
			free(rpn); free(ap); continue;
		}
		rpn[rpn_len] = '\0';

		// read service access path
		if (read_exact(fd, ap, ap_len) != (ssize_t)ap_len) {
			free(rpn); free(ap); continue;
		}
		ap[ap_len] = '\0';

		// prepare connection info for processing thread
		struct ConnectionInfo *info = malloc(sizeof(struct ConnectionInfo));
		info->rpn = rpn;
		info->ap = ap;

		// create a separate thread to process this connection
		// this allows multiple connections to be processed in parallel
		pthread_t thread;
		if (pthread_create(&thread, NULL, process_connection, info) != 0) {
			perror("Error creating connection thread");
			// cleanup on error
			free(rpn); free(ap); free(info);
			continue;
		}
		// detach thread; it will clean itself up on exit
		pthread_detach(thread);
	}
	
	// close main connection FIFO
	close(fd);
	return NULL;
}

void *client_service_bridge_placeholder(void *arg) { (void)arg; return NULL; }

// main function that starts the dispatcher
int main(void)
{
	// create directory structure and main FIFOs
	create_dispatcher_pipes();

	pthread_t install_thread, connect_thread;
	
	// start thread that processes service installation requests
	if (pthread_create(&install_thread, NULL, handle_install_requests, NULL) != 0) {
		perror("Eroare la crearea thread ului de instalare");
		return 1;
	}

	// start thread that processes client connection requests
	if (pthread_create(&connect_thread, NULL, handle_connect_requests, NULL) != 0) {
		perror("Eroare la crearea thread ului de conectare");
		return 1;
	}

	// wait for both threads (dispatcher effectively runs indefinitely)
	pthread_join(install_thread, NULL);
	pthread_join(connect_thread, NULL);

	return 0;
}