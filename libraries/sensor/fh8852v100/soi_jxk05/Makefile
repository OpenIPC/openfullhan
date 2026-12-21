SENSOR  := jxk05_mipi
FAMILY  := fh8852v100
INC     := ../../../include/$(FAMILY)
COMMON  := ../common

CFLAGS  += -O2 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -D_TIME_BITS=32 -D_FILE_OFFSET_BITS=32 -fno-stack-protector -fPIC -Wall -DISP -DARMLIB -DOS_LINUX \
           -I$(INC) -I$(INC)/isp -I$(INC)/isp_ext -I$(INC)/mipi -I$(COMMON)
LDFLAGS += -shared -nostdlib -lgcc -Wl,-soname,lib$(SENSOR).so

SRCS    := jxk05_mipi.c jxk05_mipi_param.c \
           $(COMMON)/sensor_ops.c $(COMMON)/sensor_api.c $(COMMON)/clock_ops.c

all: lib$(SENSOR).so

lib$(SENSOR).so: $(SRCS) jxk05_mipi.h
	arm-linux-gnueabi-gcc -march=armv6 -mfloat-abi=soft $(CFLAGS) $(SRCS) $(LDFLAGS) -L. -lmipi -o $@

clean:
	rm -f lib$(SENSOR).so
