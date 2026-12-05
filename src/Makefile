CC = gcc
WINDRES = windres
CFLAGS = -O2 -municode -mwindows -Wall -Wextra -Wno-unused-parameter
LIBS = -luser32 -lgdi32 -lshell32 -lshlwapi -lole32 -loleaut32 -ladvapi32 -limm32 -lwinmm -lwininet -lwinhttp -lcurl -lcomdlg32 -lm
SRC = $(wildcard *.c) $(wildcard vendor/*.c)
OBJS = $(SRC:.c=.o) qisland_res.o
SHELL = cmd.exe

Qisland.exe: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LIBS)

%.o: %.c
	$(CC) $(CFLAGS) -MMD -c $< -o $@

qisland_res.o: qisland.rc version.h
	$(WINDRES) qisland.rc -O coff -o $@

-include $(SRC:.c=.d)

clean:
	-del /q *.o *.d Qisland.exe 2>nul
	-del /q vendor\*.o vendor\*.d 2>nul
