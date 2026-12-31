# If this file doesn't exist, then make builds it with the rule below and starts over.
include config.mk
NAME=bp
CC=cc
CFLAGS=-std=c2x -Werror -D_GNU_SOURCE -fPIC -flto=auto -fvisibility=hidden \
			 -fsanitize=signed-integer-overflow -fno-sanitize-recover -DBP_PREFIX='"$(PREFIX)"'
CWARN=-Wall -Wextra -Wno-format -Wshadow
  # -Wpedantic -Wsign-conversion -Wtype-limits -Wunused-result -Wnull-dereference \
	# -Waggregate-return -Walloc-zero -Walloca -Warith-conversion -Wcast-align -Wcast-align=strict \
	# -Wdangling-else -Wdate-time -Wdisabled-optimization -Wdouble-promotion -Wduplicated-branches \
	# -Wduplicated-cond -Wexpansion-to-defined -Wfloat-conversion -Wfloat-equal -Wformat-nonliteral \
	# -Wformat-security -Wformat-signedness -Wframe-address -Winline -Winvalid-pch -Wjump-misses-init \
	# -Wlogical-op -Wlong-long -Wmissing-format-attribute -Wmissing-include-dirs -Wmissing-noreturn \
	# -Wnull-dereference -Woverlength-strings -Wpacked -Wpacked-not-aligned -Wpointer-arith \
	# -Wredundant-decls -Wshadow -Wshadow=compatible-local -Wshadow=global -Wshadow=local \
	# -Wsign-conversion -Wstack-protector -Wsuggest-attribute=const -Wswitch-default -Wswitch-enum \
	# -Wsync-nand -Wtrampolines -Wundef -Wunsuffixed-float-constants -Wunused -Wunused-but-set-variable \
	# -Wunused-const-variable -Wunused-local-typedefs -Wunused-macros -Wvariadic-macros -Wvector-operation-performance \
	# -Wvla -Wwrite-strings
OSFLAGS != case $$(uname -s) in *BSD|Darwin) echo '-D_BSD_SOURCE';; Linux) echo '-D_GNU_SOURCE';; *) echo '-D_DEFAULT_SOURCE';; esac
EXTRA=
G=
O=-O3
ALL_FLAGS=$(CFLAGS) $(OSFLAGS) -DBP_NAME="\"$(NAME)\"" $(EXTRA) $(CWARN) $(G) $(O)

LIBFILE=lib$(NAME).so
CFILES=pattern.c utils.c match.c files.c printmatch.c utf8.c
HFILES=files.h match.h pattern.h printmatch.h unicode_tables.h utf8.h utils.h
OBJFILES=$(CFILES:.c=.o)

# Use this repository's grammar files by default instead of the installed ones:
export BP_GRAMMARS?=$(CURDIR)/grammars

$(NAME): $(OBJFILES) bp.c
	$(CC) $(ALL_FLAGS) -o $@ $(OBJFILES) bp.c

config.mk:
	bash ./configure.sh

$(LIBFILE): pattern.o utils.o match.o utf8.o
	$(CC) $^ $(ALL_FLAGS) -Wl,-soname,$(LIBFILE) -shared -o $@

all: $(NAME) bp.1

# To update to a newer version of Unicode, change this version and run `make unicode-tables`.
UNICODE_VERSION=18.0.0
UNICODE_DIR=unicode/$(UNICODE_VERSION)
UNICODE_FILES=$(addprefix $(UNICODE_DIR)/,CaseFolding.txt DerivedCoreProperties.txt \
				extracted/DerivedGeneralCategory.txt emoji/emoji-data.txt)

# Download Unicode's data files. Only unicode-tables and test-unicode need them.
$(UNICODE_FILES):
	mkdir -p $(@D)
	curl -fsSL -o $@.tmp https://www.unicode.org/Public/$(UNICODE_VERSION)/ucd/$(@:$(UNICODE_DIR)/%=%) && mv $@.tmp $@

# Regenerate unicode_tables.h. The header is checked in and has no rule of its own, so building bp never
# needs a network connection. The temporary file keeps the old header if the script fails.
unicode-tables: $(UNICODE_FILES)
	python3 unicode_tables.py $(UNICODE_DIR) > unicode_tables.h.tmp && mv unicode_tables.h.tmp unicode_tables.h

%.o: %.c $(HFILES)
	$(CC) -c $(ALL_FLAGS) -o $@ $<

# Pandoc has its own version of Lua, which can't load modules for the version that LUA_CPATH is for:
bp.1: bp.1.md
	env -u LUA_PATH -u LUA_CPATH pandoc --lua-filter=.pandoc/bold-code.lua -s $< -t man -o $@

tags: $(CFILES) bp.c
	ctags *.c *.h

clean:
	rm -f $(NAME) $(ASAN_NAME) $(OBJFILES) $(CONFORMANCE_DRIVER)
	@cd Lua && make clean

lua:
	@cd Lua && make

luatest:
	@cd Lua && make test

test: $(NAME)
	bash tests/run.sh check

test-update: $(NAME)
	bash tests/run.sh update

# Compare identifiers, sets of characters and case-insensitive matching with Unicode's data files:
test-unicode: $(NAME) $(UNICODE_FILES)
	python3 tests/unicode.py $(UNICODE_DIR)

CONFORMANCE_DRIVER=tests/conformance/driver

$(CONFORMANCE_DRIVER): tests/conformance/driver.c $(OBJFILES) $(HFILES)
	$(CC) $(ALL_FLAGS) -o $@ tests/conformance/driver.c $(OBJFILES)

# Check the JSON cases that other implementations of BP can use:
test-conformance: $(CONFORMANCE_DRIVER)
	python3 tests/conformance/run.py check

# Write BP's results into the JSON cases:
conformance-update: $(CONFORMANCE_DRIVER)
	python3 tests/conformance/run.py update

ASAN_NAME=$(NAME)-asan
ASAN_FLAGS=-std=c2x -D_GNU_SOURCE -DBP_PREFIX='"$(PREFIX)"' -DBP_NAME="\"$(NAME)\"" $(EXTRA) $(CWARN) \
					 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined

$(ASAN_NAME): $(CFILES) $(HFILES) bp.c
	$(CC) $(ASAN_FLAGS) -o $@ $(CFILES) bp.c

# Run the tests with AddressSanitizer, LeakSanitizer and UBSan:
test-asan: $(ASAN_NAME)
	BP=./$(ASAN_NAME) bash tests/run.sh check

# Look for bugs with random patterns. Pass flags like this: make fuzz FUZZ_FLAGS="--count 1000"
fuzz: $(ASAN_NAME)
	python3 tests/fuzz.py $(FUZZ_FLAGS)

# Run the tests under valgrind (slow):
test-valgrind: $(NAME)
	WRAP="valgrind -q --error-exitcode=99 --leak-check=full --errors-for-leak-kinds=definite" TEST_TIMEOUT=60 \
		bash tests/run.sh check

# Compare against grep and ripgrep (slow):
bench: $(NAME)
	BP=./$(NAME) bash bench/run.sh

tutorial:
	./tutorial.sh

leaktest: bp
	valgrind --leak-check=full ./bp -l -g ./grammars/bp.bp '{Grammar}' ./grammars/bp.bp

splint:
	splint -posix-lib -weak -unrecog -initallelements -fullinitblock $(CFILES) bp.c

#splint:
#	splint -posix-lib -checks -mustfreefresh -mustfreeonly -temptrans -immediatetrans -branchstate \
#		-compmempass -nullret -nullpass -nullderef -kepttrans -boolops -initallelements -fullinitblock \
#		-compdef -usereleased -unrecog -dependenttrans -predboolothers -ownedtrans -unqualifiedtrans \
#		-onlytrans -usedef -nullassign -compdestroy -globstate -nullstate -statictrans -predboolint \
#		$(CFILES) bp.c

install: $(NAME) bp.1
	mkdir -p -m 755 "$(PREFIX)/man/man1" "$(PREFIX)/bin" "$(PREFIX)/share/$(NAME)"
	cp -r grammars "$(PREFIX)/share/$(NAME)/"
	cp bp.1 "$(PREFIX)/man/man1/$(NAME).1"
	rm -f "$(PREFIX)/bin/$(NAME)"
	cp $(NAME) "$(PREFIX)/bin/"

install-lib: $(LIBFILE) bp.1
	mkdir -p -m 755 "$(PREFIX)/lib" "$(PREFIX)/include/$(NAME)"
	cp $(LIBFILE) "$(PREFIX)/lib"
	cp pattern.h match.h utf8.h "$(PREFIX)/include/$(NAME)"

uninstall:
	rm -rf "$(PREFIX)/bin/$(NAME)" "$(PREFIX)/man/man1/$(NAME).1" "$(PREFIX)/share/$(NAME)"

profile_grammar: bp
	perf stat -r 100 -e L1-dcache-loads,L1-dcache-load-misses,L1-dcache-stores -e cycles ./bp -f plain -g bp '{Grammar}' grammars/bp.bp >/dev/null

profile_pattern: bp
	perf stat -r 1 -e L1-dcache-loads,L1-dcache-load-misses,L1-dcache-stores -e cycles ./bp -f plain '{id parens}' /usr/include/*.h >/dev/null

.PHONY: all clean install install-lib uninstall leaktest splint test test-update test-asan test-valgrind test-conformance test-unicode unicode-tables conformance-update fuzz bench tutorial lua profile luatest
