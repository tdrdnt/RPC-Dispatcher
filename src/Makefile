DISPATCHER_NAME := dispatcher
SERVICE_NAME := service
CLIENT_NAME := client
COMPILER := gcc
CFLAGS := -Wall -Wextra -g -I.

all: build

build: $(DISPATCHER_NAME) $(SERVICE_NAME) $(CLIENT_NAME)

$(DISPATCHER_NAME): dispatcher.o utils.o
	$(COMPILER) $(CFLAGS) -o $(DISPATCHER_NAME) dispatcher.o utils.o -lpthread

$(SERVICE_NAME): service.o utils.o
	$(COMPILER) $(CFLAGS) -o $(SERVICE_NAME) service.o utils.o

$(CLIENT_NAME): client.o utils.o
	$(COMPILER) $(CFLAGS) -o $(CLIENT_NAME) client.o utils.o

dispatcher.o: dispatcher.c utils.h protocol/components.h
	$(COMPILER) $(CFLAGS) -c dispatcher.c -o dispatcher.o

service.o: service.c utils.h protocol/components.h
	$(COMPILER) $(CFLAGS) -c service.c -o service.o

client.o: client.c utils.h protocol/components.h
	$(COMPILER) $(CFLAGS) -c client.c -o client.o

utils.o: utils.c utils.h
	$(COMPILER) $(CFLAGS) -c utils.c -o utils.o

run-dispatcher: $(DISPATCHER_NAME)
	./$(DISPATCHER_NAME)

clean:
	rm -f $(DISPATCHER_NAME) $(SERVICE_NAME) $(CLIENT_NAME) *.o
