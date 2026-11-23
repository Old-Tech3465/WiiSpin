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

# --- optional Wii disc-slot LED -------------------------------------------
WIILIGHT_DIR  := third_party/wiilight
HAVE_WIILIGHT := $(if $(and $(wildcard $(WIILIGHT_DIR)/wiilight.h),\
                            $(wildcard $(WIILIGHT_DIR)/libwiilight.a)),1,0)

CFLAGS   = -g -O2 -Wall $(MACHDEP) $(INCLUDE)
CXXFLAGS = $(CFLAGS)
LDFLAGS  = $(MACHDEP) -Wl,-Map,$(notdir $@).map

LIBS    := -lfat -lwiiuse -lbte -logc -lm
LIBDIRS := $(PORTLIBS)

ifeq ($(HAVE_WIILIGHT),1)
CFLAGS   += -DENABLE_WIILIGHT
INCLUDES += $(WIILIGHT_DIR)
LIBS     := -lwiilight $(LIBS)
LIBDIRS  += $(WIILIGHT_DIR)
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
	@echo ">>> disc-slot LED: ENABLED (libwiilight found)"
else
	@echo ">>> disc-slot LED: DISABLED - the LED will not light."
	@echo ">>> To enable, place these two files and rebuild:"
	@echo ">>>   $(WIILIGHT_DIR)/wiilight.h"
	@echo ">>>   $(WIILIGHT_DIR)/libwiilight.a"
endif
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

wiilight-status:
	@echo "HAVE_WIILIGHT=$(HAVE_WIILIGHT)"
	@ls -l $(WIILIGHT_DIR) 2>/dev/null || echo "no $(WIILIGHT_DIR) directory"

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).elf $(TARGET).dol

else
DEPENDS := $(OFILES:.o=.d)
$(OUTPUT).dol: $(OUTPUT).elf
$(OUTPUT).elf: $(OFILES)
-include $(DEPENDS)
endif