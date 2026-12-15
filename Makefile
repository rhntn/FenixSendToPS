.SUFFIXES:
ifeq ($(strip $(PSL1GHT)),)
$(error "Please set PSL1GHT in your environment. export PSL1GHT=<path to PSL1GHT>")
endif

include $(PSL1GHT)/ppu_rules

TARGET		:=	ps3drop
BUILD		:=	build
SOURCES		:=	source
INCLUDES	:=	include
DATA		:=	data
PKGFILES	:=	pkgfiles

TITLE		:=	Fenix Send to PS
APPID		:=	PSDROP001
CONTENTID	:=	UP0001-$(APPID)_00-0000000000000000
SFOXML		:=	$(CURDIR)/sfo.xml
ICON0		:=	$(CURDIR)/$(PKGFILES)/ICON0.PNG

CFLAGS		:=	-O2 -Wall -Wno-unused-variable -mcpu=cell -std=gnu99 $(MACHDEP) $(INCLUDE)
CXXFLAGS	:=	-O2 -Wall -mcpu=cell $(MACHDEP) $(INCLUDE)
LDFLAGS		:=	$(MACHDEP) -Wl,-Map,$(notdir $@).map

LIBS		:=	-lya2d -lfont3d -ltiny3d -lfreetype -lz -lsimdmath -lgcm_sys -lrsx \
				-lio -lsysutil -lrt -llv2 -lpngdec -ljpgdec -lsysmodule -lsysfs -lnetctl -lnet -lstdc++ -lm

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
					$(foreach dir,$(DATA),$(CURDIR)/$(dir))
export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CXXFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.S)))
BINFILES	:=	$(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

export LD	:=	$(CC)
export OFILES	:=	$(BINFILES:.bin=.bin.o) $(CFILES:.c=.o) $(CXXFILES:.cpp=.o) $(SFILES:.S=.o)
export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
					$(LIBPSL1GHT_INC) \
					-I$(PORTLIBS)/include/freetype2 \
					-I$(CURDIR)/$(BUILD) -I$(PORTLIBS)/include

export LIBPATHS	:=	$(LIBPSL1GHT_LIB) -L$(PORTLIBS)/lib

.PHONY: $(BUILD) clean pkg

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@rm -fr $(BUILD) $(OUTPUT).elf $(OUTPUT).self $(OUTPUT).fake.self $(OUTPUT)*.pkg

pkg: $(BUILD) $(OUTPUT).pkg

else

DEPENDS	:=	$(OFILES:.o=.d)

$(OUTPUT).self: $(OUTPUT).elf
$(OUTPUT).elf: $(OFILES)

-include $(DEPENDS)

endif
