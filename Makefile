# Output library and object files live under build/
# Ensure we're working within the KOS environment.
ifeq ($(origin KOS_BASE),undefined)
    $(error KOS_BASE path not set. Source your environ.sh script first!)
endif

TARGET = build/libdreamroq.a
BUILD  = build

# List all of your C files here
SRCS  = src/dreamroq-player.c src/dreamroqlib.c
SRCS += src/libdcmc/timer.c
SRCS += src/libdcmc/roq_audio.c
SRCS += src/libdcmc/snddrv.c

#AICA Audio Driver
KOS_CFLAGS += -Iinclude -Isrc/libdcmc/

OBJS = $(SRCS:%.c=$(BUILD)/%.o)

# Install location: the KOS sysroot, like sh4zam. On KOS >= 2.2.3,
# environ.sh sets KOS_SYSROOT=$(KOS_BASE)/sysroot/$(KOS_ARCH) and puts
# its lib/ and include/ on the compiler search paths. Older KOS has no
# sysroot and puts the kos-ports tree on the search paths instead, so
# fall back to KOS_PORTS there. Override with PREFIX (or the subdirs).
PREFIX     ?= $(if $(KOS_SYSROOT),$(KOS_SYSROOT),$(KOS_PORTS))
INCLUDEDIR ?= $(PREFIX)/include/dreamroq
LIBDIR     ?= $(PREFIX)/lib

ifeq ($(PREFIX),)
    $(error No install prefix: set KOS_SYSROOT (or KOS_PORTS), or pass PREFIX=<dir> to make)
endif

.PHONY: all build install uninstall reinstall samples clean

all: build

$(BUILD)/%.o: %.c
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -c $< -o $@

$(TARGET): $(OBJS)
	$(KOS_AR) rcs $@ $(OBJS)

build: $(TARGET)

# Installs as a KOS port (sh4zam-style): symlinks into the sysroot
# pointing back into this tree, so rebuilds are picked up downstream
# without reinstalling. Run `make uninstall` before deleting the tree.
install: build
	mkdir -p $(LIBDIR) $(dir $(INCLUDEDIR))
	ln -sf $(CURDIR)/$(TARGET) $(LIBDIR)/libdreamroq.a
	rm -rf $(INCLUDEDIR)
	ln -sf $(CURDIR)/include $(INCLUDEDIR)

# Uninstalls the static library from the KOS sysroot.
uninstall:
	rm -f $(LIBDIR)/libdreamroq.a
	rm -f $(INCLUDEDIR)

# Reinstalls the static library into the KOS sysroot.
reinstall: uninstall install

samples: install
	$(KOS_MAKE) -C samples all

clean:
	-rm -rf $(BUILD) output.bin

include $(KOS_BASE)/Makefile.rules