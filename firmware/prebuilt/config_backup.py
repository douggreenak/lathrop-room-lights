"""Save or restore the controller's schedule over USB (used by flash.sh around a flash).

  python config_backup.py save PORT FILE      reads the config (GET) into FILE; exit 1 if it could not
  python config_backup.py restore PORT FILE   sends FILE back (SET); exit 1 if the controller refused it

Opening the port resets most ESP32 boards, so both wait for the controller to answer PING first.
"""
import json, sys, time
import serial  # installed with esptool


def lines(s, timeout):
    end, buf = time.time() + timeout, b""
    while time.time() < end:
        buf += s.read(s.in_waiting or 1)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            yield line.decode("utf-8", "replace").strip()


def ask(s, cmd, prefix, timeout=4):
    s.reset_input_buffer()
    data = (cmd + "\n").encode()
    for i in range(0, len(data), 128):  # small pieces: the controller's USB input buffer is small
        s.write(data[i:i + 128]); s.flush(); time.sleep(0.015)
    for line in lines(s, timeout):
        if line.startswith(prefix) or line.startswith("ERR"):
            return line
    return None


def connect(port):
    s = serial.Serial(port, 115200, timeout=0.2)
    end = time.time() + 15
    while time.time() < end:
        if ask(s, "PING", "PONG", 1.5) == "PONG":
            return s
    sys.exit("The controller did not answer on " + port)


def main():
    what, port, path = sys.argv[1:4]
    s = connect(port)
    if what == "save":
        r = ask(s, "GET", "CFG ")
        cfg = json.loads(r[4:]) if r and r.startswith("CFG ") else None
        if not cfg or "days" not in cfg:
            print("No saved schedule on the controller (it uses the built-in one): nothing to keep.")
            sys.exit(1)
        open(path, "w").write(json.dumps(cfg))
        print("Schedule saved to " + path)
    else:
        cfg = json.load(open(path))
        r = ask(s, "SET " + json.dumps(cfg, separators=(",", ":")), "OK", 8)
        if r != "OK":
            sys.exit("The controller did not take the schedule back (" + str(r) + "). Send it from the page: Open file, then Send.")
        print("Schedule restored.")


main()
