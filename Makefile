EE_BIN = htmlviewer.elf
EE_OBJS = main.o
EE_LIBS = -ldebug -lpad -lc -lkernel

all: $(EE_BIN)

clean:
	rm -f $(EE_BIN) $(EE_OBJS)

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
