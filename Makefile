CC      ?= gcc
WINDRES ?= windres
CFLAGS  ?= -O2 -Wall -Wextra
LDFLAGS ?= -s -mwindows
LIBS    := -lhid -lsetupapi

TARGET  := LogitechWheelRevLedsOff.exe
SRC     := logitech_wheel_rev_leds_off.c
RC      := app.rc
RES     := app.res

.PHONY: all cli clean

all: $(TARGET)

$(RES): $(RC) icon.ico
	$(WINDRES) $(RC) -O coff -o $(RES)

$(TARGET): $(SRC) $(RES)
	$(CC) $(CFLAGS) $(LDFLAGS) $(SRC) $(RES) -o $(TARGET) $(LIBS)

cli: $(SRC) $(RES)
	$(CC) $(CFLAGS) $(SRC) $(RES) -o LogitechWheelRevLedsOff-cli.exe $(LIBS)

clean:
	rm -f $(TARGET) LogitechWheelRevLedsOff-cli.exe $(RES)
