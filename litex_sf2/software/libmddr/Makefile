include ../include/generated/variables.mak
include $(SOC_DIRECTORY)/software/common.mak

OBJECTS = mddr_init.o

all: libmddr.a

%.o: $(LIBMDDR_DIRECTORY)/%.c
	$(compile)

libmddr.a: $(OBJECTS)
	$(AR) crs libmddr.a $(OBJECTS)

clean:
	$(RM) $(OBJECTS) libmddr.a .*~ *~

.PHONY: all clean