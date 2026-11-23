.SUFFIXES:
ifeq ($(strip $(DEVKITPPC)),)
$(error "Please set DEVKITPPC in your environment. export DEVKITPPC=<path to>devkitPPC")
endif
include $(DEVKITPPC)/wii_rules

TARGET   := sendspin-wii
BUILD    := build
SOURCES  := src third_party
DATA     :=
INCLUDES := src third_party

# --- optional Wii disc-slot LED (libwiilight by Cboomf, Beta 1) ------------
# Two supported locations:
#   vendor/wiilight/{wiilight.h,libwiilight.a}                    <- committed, CI
#   $(DEVKITPRO)/libogc/include/wiilight.h + lib/wii/libwiilight.a <- local install
# third_party/ is gitignored (fetched sources), so the library lives in vendor/.
WIILIGHT_VENDOR := vendor/wiilight
HAVE_VENDOR := $(if $(and $(wildcard $(WIILIGHT_VENDOR)/wiilight.h),\
                          $(wildcard $(WIILIGHT_VENDOR)/libwiilight.a)),1,0)
HAVE_SYSTEM := $(if $(and $(wildcard $(DEVKITPRO)/libogc/include/wiilight.h),\
                          $(wildcard $(DEVKITPRO)/libogc/lib/wii/libwiilight.a)),1,0)
HAVE_WIILIGHT := $(if $(filter 00,$(HAVE_VENDOR)$(HAVE_SYSTEM)),0,1)

CFLAGS   = -g -O2 -Wall $(MACHDEP) $(INCLUDE)
CXXFLAGS = $(CFLAGS)
LDFLAGS  = $(MACHDEP) -Wl,-Map,$(notdir $@).map

LIBS    := -lfat -lwiiuse -lbte -logc -lm
LIBDIRS := $(PORTLIBS)

ifneq ($(HAVE_VENDOR)$(HAVE_SYSTEM),00)
CFLAGS += -DENABLE_WIILIGHT
LIBS   := -lwiilight $(LIBS)
ifeq ($(HAVE_VENDOR),1)
INCLUDES += $(WIILIGHT_VENDOR)
LIBDIRS  += $(WIILIGHT_VENDOR)
endif
endif

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT  := $(CURDIR)/$(TARGET)
export VPATH   := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR := $(CURDIR)/$(BUILD)

CFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))

# Link with the CROSS compiler driver, not the host ld.
export LD := $(CC)

export OFILES := $(CFILES:.c=.o)

export INCLUDE := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                  $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                  -I$(CURDIR)/$(BUILD) \
                  -I$(DEVKITPRO)/libogc/include \
                  -I$(DEVKITPRO)/libogc/include/ogc
export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib) \
                   $(foreach dir,$(LIBDIRS),-L$(CURDIR)/$(dir)) \
                   -L$(DEVKITPRO)/libogc/lib/wii

.PHONY: $(BUILD) clean wiilight-status
$(BUILD):
	@[ -d $@ ] || mkdir -p $@
ifeq ($(HAVE_WIILIGHT),1)
	@echo ">>> disc-slot LED: BUILT IN (vendor=$(HAVE_VENDOR) libogc=$(HAVE_SYSTEM))"
	@echo ">>> It stays off until disc_light=1 or you hold B and tap 2."
else
	@echo ">>> disc-slot LED: NOT BUILT IN - the LED cannot light."
	@echo ">>> Commit these two files to enable it:"
	@echo ">>>   $(WIILIGHT_VENDOR)/wiilight.h"
	@echo ">>>   $(WIILIGHT_VENDOR)/libwiilight.a"
endif
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

wiilight-status:
	@echo "HAVE_VENDOR=$(HAVE_VENDOR)  HAVE_SYSTEM=$(HAVE_SYSTEM)  HAVE_WIILIGHT=$(HAVE_WIILIGHT)"
	@ls -l $(WIILIGHT_VENDOR) 2>/dev/null || echo "no $(WIILIGHT_VENDOR) directory"

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).elf $(TARGET).dol

else
DEPENDS := $(OFILES:.o=.d)
$(OUTPUT).dol: $(OUTPUT).elf
$(OUTPUT).elf: $(OFILES)
-include $(DEPENDS)
endif