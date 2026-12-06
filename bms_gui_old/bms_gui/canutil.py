"""
Opens a python-can bus, smoothing over the Windows-specific bits:

* gs_usb (candleLight firmware, e.g. DSD Tech SH-C30A / CANable): python-can talks to
  it through pyusb, which needs the libusb DLL. The `libusb-package` pip package ships
  that DLL; we put its folder on PATH so pyusb finds it without a manual install.
* gs_usb wants the device index as a number, not text.
"""
import os


def prepare_usb_backend():
    try:
        import libusb_package
    except ImportError:
        return
    lib = libusb_package.get_library_path()
    if lib:
        folder = str(lib.parent)
        if folder not in os.environ.get("PATH", ""):
            os.environ["PATH"] = folder + os.pathsep + os.environ.get("PATH", "")
        if hasattr(os, "add_dll_directory"):
            try:
                os.add_dll_directory(folder)
            except OSError:
                pass


def open_bus(interface, channel, bitrate):
    import can
    if interface == "gs_usb":
        prepare_usb_backend()
        channel = int(channel) if str(channel).strip().isdigit() else 0
    try:
        return can.Bus(interface=interface, channel=channel, bitrate=bitrate)
    except Exception as e:  # noqa: BLE001 - add a hint, keep the original message
        msg = str(e)
        if "No backend available" in msg:
            msg += " (libusb not found: run  pip install libusb-package)"
        elif "Cannot find device" in msg:
            msg += " (is the adapter plugged in and the BOOT switch OFF?)"
        elif "No module named" in msg:
            msg += " (run  pip install -r requirements.txt)"
        raise RuntimeError(msg) from e
