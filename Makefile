CC ?= gcc
CFLAGS ?= -O2
CFLAGS += -std=c11 -Wall -Wextra

PREFIX ?= /opt/trinity
BINDIR ?= $(PREFIX)/bin
APPSDIR ?= $(PREFIX)/share/applnk/System/ScreenSavers
DESTDIR ?=

TARGET = hypergraph-2.kss
DESKTOP = hypergraph-2.desktop
OBJS = main.o hypergraph.o render.o

LDLIBS = -lX11 -lGL -lGLU -lm

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)

main.o: main.c hypergraph.h render.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c main.c -o $@

hypergraph.o: hypergraph.c hypergraph.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c hypergraph.c -o $@

render.o: render.c render.h hypergraph.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c render.c -o $@

install: all
	install -d $(DESTDIR)$(BINDIR) $(DESTDIR)$(APPSDIR)
	install -m 755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)
	install -m 644 $(DESKTOP) $(DESTDIR)$(APPSDIR)/$(DESKTOP)

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET)
	rm -f $(DESTDIR)$(APPSDIR)/$(DESKTOP)

clean:
	rm -f $(TARGET) $(OBJS)

.PHONY: all install uninstall clean
