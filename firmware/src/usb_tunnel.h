/*
 * Test builds only (env:usbtest): carries TCP connections to our own web server over the USB serial port, so the
 * real firmware can be tested end to end without a usable network. Host side: tools/usb_tunnel.py.
 */
#pragma once
void usb_tunnel_run(void); /* takes over UART0 until the next reset */
