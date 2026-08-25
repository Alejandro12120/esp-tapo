CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -O2
INCLUDES = -I../components/tapo -I.
LIBS = -lmbedcrypto -pthread

OBJS = test_tapo.o tapo_cipher.o tapo_client.o tapo_http.o tapo_transport_posix.o

.PHONY: all run test clean

all: test_tapo

test_tapo: $(OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $(OBJS) $(LIBS)

%.o: %.cpp
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

tapo_cipher.o: ../components/tapo/tapo_cipher.cpp
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

tapo_client.o: ../components/tapo/tapo_client.cpp
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

tapo_http.o: ../components/tapo/tapo_http.cpp
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

PORT ?= 8130
PLUG_PORT ?= 8131
USER ?= test@example.com
PASS ?= testpass

run: test_tapo
	python3 ../mock/tapo_mock_server.py --port $(PORT) --username $(USER) --password $(PASS) & echo $$! > mock.pid
	python3 ../mock/tapo_mock_server.py --port $(PLUG_PORT) --type plug --username $(USER) --password $(PASS) & echo $$! >> mock.pid
	sleep 0.7
	./test_tapo 127.0.0.1 $(PORT) $(PLUG_PORT) $(USER) $(PASS)
	rc=$$?; while read pid; do kill $$pid 2>/dev/null; done < mock.pid; rm -f mock.pid; exit $$rc

# Alias for: docker compose run --rm test
test: run

clean:
	rm -f $(OBJS) test_tapo mock.pid