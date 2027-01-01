# lev host-side build: unit tests for the portable core (src/core).
# Needs only a C++11 compiler and python3 (for regenerating vectors).

CXX      ?= g++
CXXFLAGS ?= -std=c++11 -Wall -Wextra -Werror -pedantic -g -O1
SAN      := -fsanitize=address,undefined -fno-sanitize-recover=all
CORE     := src/core/LevCodec.cpp src/core/LevFrame.cpp src/core/LevSession.cpp src/core/LevRegistry.cpp

.PHONY: check-names test-kotlin test-client arduino-stubs test vectors check-vectors embedded-flags clean

test: build/test_core build/test_session build/test_registry build/test_lev build/test_ble
	./build/test_core
	./build/test_session
	./build/test_registry
	./build/test_lev
	./build/test_ble

build/test_core: test/test_core.cpp test/vectors.inc $(wildcard src/core/*.h) $(CORE)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(SAN) -o $@ test/test_core.cpp src/core/LevCodec.cpp src/core/LevFrame.cpp

build/test_session: test/test_session.cpp test/vectors.inc $(wildcard src/core/*.h) $(CORE)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(SAN) -o $@ test/test_session.cpp $(CORE)

build/test_registry: test/test_registry.cpp test/vectors.inc $(wildcard src/core/*.h) $(CORE)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(SAN) -o $@ test/test_registry.cpp $(CORE)

build/test_lev: test/test_lev.cpp src/Lev.cpp src/LevMain.h src/LevTransport.h $(wildcard src/core/*.h) $(CORE)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(SAN) -o $@ test/test_lev.cpp src/Lev.cpp $(CORE)

build/test_ble: test/test_ble.cpp src/LevBleLink.h src/LevTransport.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(SAN) -o $@ test/test_ble.cpp

build/lev_sim: tools/lev_sim.cpp src/Lev.cpp src/LevMain.h src/LevTransport.h $(wildcard src/core/*.h) $(CORE)
	@mkdir -p build
	$(CXX) -std=c++11 -Wall -Wextra -Werror -pedantic -O1 -g -o $@ tools/lev_sim.cpp src/Lev.cpp $(CORE)

# End to end: the Python client drives the real firmware code through a pipe.
test-client: build/lev_sim tools/lev_client.py
	python3 test/test_client.py

# Kotlin protocol module (android/protocol). Uses the Kotlin compiler that ships inside
# Gradle, so no downloads are needed. Set KOTLIN_LIB to a Gradle 'lib' directory if yours is elsewhere.
KOTLIN_LIB ?= $(firstword $(wildcard /opt/gradle*/lib $(GRADLE_HOME)/lib /usr/share/gradle*/lib))
KT_CP = $(shell ls $(KOTLIN_LIB)/kotlin-compiler-embeddable-*.jar $(KOTLIN_LIB)/kotlin-stdlib-[0-9]*.jar $(KOTLIN_LIB)/kotlin-script-runtime-*.jar $(KOTLIN_LIB)/kotlin-reflect-*.jar $(KOTLIN_LIB)/kotlin-daemon-embeddable-*.jar $(KOTLIN_LIB)/trove4j*.jar $(KOTLIN_LIB)/annotations-*.jar $(KOTLIN_LIB)/kotlinx-coroutines-core-jvm-*.jar 2>/dev/null | tr '\n' ':')
KT_STDLIB = $(firstword $(wildcard $(KOTLIN_LIB)/kotlin-stdlib-[0-9]*.jar))
test-kotlin: build/lev_sim
	@test -n "$(KT_STDLIB)" || (echo "Kotlin compiler not found: set KOTLIN_LIB to a Gradle lib directory"; exit 1)
	@rm -rf build/kt && mkdir -p build/kt
	java -cp "$(KT_CP)" org.jetbrains.kotlin.cli.jvm.K2JVMCompiler -no-stdlib -cp $(KT_STDLIB) -nowarn \
	  -d build/kt android/protocol/src/main/kotlin android/protocol/src/test/kotlin \
	  android/core/src/main/kotlin android/core/src/test/kotlin
	java -cp build/kt:$(KT_STDLIB) io.github.deepanharsha.lev.protocol.TestMainKt \
	  android/protocol/src/test/resources/vectors.tsv build/lev_sim
	java -cp build/kt:$(KT_STDLIB) io.github.deepanharsha.lev.core.CoreTestMainKt \
	  android/protocol/src/test/resources/vectors.tsv build/lev_sim

# Windows and macOS treat names that differ only in case as the same file, so a checkout
# there silently loses one of them (this broke `#include <LEV.h>` for a Windows user).
check-names:
	@d=$$(git ls-files | tr 'A-Z' 'a-z' | sort | uniq -d); \
	  if [ -n "$$d" ]; then echo "file names that differ only in case:"; echo "$$d"; exit 1; else echo "no case-colliding file names"; fi

# Regenerate test vectors from the Python reference codec.
vectors:
	python3 -I tools/levp_ref.py --export-cpp test/vectors.inc
	python3 -I tools/levp_ref.py --export-tsv android/protocol/src/test/resources/vectors.tsv

# Fail if the committed vectors are out of date.
check-vectors:
	@python3 -I tools/levp_ref.py --export-cpp build/vectors.check.inc 2>/dev/null || \
	  (mkdir -p build && python3 -I tools/levp_ref.py --export-cpp build/vectors.check.inc)
	@diff -q test/vectors.inc build/vectors.check.inc && echo "vectors up to date"
	@python3 -I tools/levp_ref.py --export-tsv build/vectors.check.tsv >/dev/null && diff -q android/protocol/src/test/resources/vectors.tsv build/vectors.check.tsv && echo "kotlin vectors up to date"

# The core must compile the way it will on a microcontroller: no exceptions,
# no RTTI, size-optimised, and with the optional parts compiled out.
embedded-flags:
	@mkdir -p build
	$(CXX) -std=c++11 -Wall -Wextra -Werror -Os -fno-exceptions -fno-rtti -c src/core/LevCodec.cpp -o build/LevCodec.o
	$(CXX) -std=c++11 -Wall -Wextra -Werror -Os -fno-exceptions -fno-rtti -c src/core/LevFrame.cpp -o build/LevFrame.o
	$(CXX) -std=c++11 -Wall -Wextra -Werror -Os -fno-exceptions -fno-rtti -c src/core/LevSession.cpp -o build/LevSession.o
	$(CXX) -std=c++11 -Wall -Wextra -Werror -Os -fno-exceptions -fno-rtti -DLEV_NO_CRC8 -DLEV_MAX_FRAME=128 -c src/core/LevCodec.cpp -o build/LevCodec.nocrc.o
	$(CXX) -std=c++11 -Wall -Wextra -Werror -Os -fno-exceptions -fno-rtti -DLEV_NO_CRC8 -DLEV_MAX_FRAME=128 -c src/core/LevFrame.cpp -o build/LevFrame.nocrc.o
	$(CXX) -std=c++11 -Wall -Wextra -Werror -Os -fno-exceptions -fno-rtti -DLEV_NO_CRC8 -DLEV_MAX_FRAME=128 -c src/core/LevSession.cpp -o build/LevSession.nocrc.o
	$(CXX) -std=c++11 -Wall -Wextra -Werror -Os -fno-exceptions -fno-rtti -c src/core/LevRegistry.cpp -o build/LevRegistry.o
	$(CXX) -std=c++11 -Wall -Wextra -Werror -Os -fno-exceptions -fno-rtti -DLEV_NO_CRC8 -DLEV_MAX_FRAME=128 -c src/core/LevRegistry.cpp -o build/LevRegistry.nocrc.o
	$(CXX) -std=c++11 -Wall -Wextra -Werror -Os -fno-exceptions -fno-rtti -c src/Lev.cpp -o build/Lev.o
	$(MAKE) arduino-stubs
	@echo "embedded-style compile OK"

# Syntax-check the Arduino-only headers against stand-in libraries.
arduino-stubs:
	@mkdir -p build
	$(CXX) -std=c++11 -Wall -Wextra -Werror -fsyntax-only -DESP32 -Itest/stubs test/stubs/wifi_check.cpp
	$(CXX) -std=c++11 -Wall -Wextra -Werror -fsyntax-only -DESP8266 -Itest/stubs test/stubs/wifi_check.cpp
	$(CXX) -std=c++11 -Wall -Wextra -Werror -fsyntax-only -DESP32 -Itest/stubs test/stubs/spp_check.cpp
	@for ex in examples/*/*.ino; do \
	  echo "syntax check $$ex"; \
	  $(CXX) -std=c++11 -Wall -Wextra -Werror -fsyntax-only -x c++ -include Arduino.h -DARDUINO=10800 -DESP32 -Itest/stubs -Isrc $$ex || exit 1; \
	done
	$(CXX) -std=c++11 -Wall -Wextra -Werror -fsyntax-only -DARDUINO=10800 -DESP8266 -Itest/stubs -Isrc src/Lev.cpp

clean:
	rm -rf build
