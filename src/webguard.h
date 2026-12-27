#ifndef WEBGUARD_H
#define WEBGUARD_H

#include <WebServer.h>
#include <lwip/sockets.h>
#include <esp_heap_caps.h>

// The web server reads a request to its end, and waits up to 5 seconds for each line. The main loop stood still for that long when a
// connection sent half a request. This one gives it a request only when all of it is there
class RadioWebServer : public WebServer {
  public:
    RadioWebServer(int port) : WebServer(port) {}
    bool chunks() { return _chunked; }
    bool endChunks() {
      const bool was = _chunked;
      _chunked = false;
      return was;
    }
    void handleClient() override {
      if (_currentStatus == HC_NONE) {
        _currentClient = _server.accept();
        if (_currentClient.fd() < 0) return;
        _currentStatus = HC_WAIT_READ;
        _statusChange = millis();
      }
      if (_currentStatus == HC_WAIT_READ) {
        char text[513];
        const int fd = _currentClient.fd(), n = fd < 0 ? 0 : recv(fd, text, sizeof(text) - 1, MSG_PEEK | MSG_DONTWAIT);
        const uint32_t since = millis() - _statusChange;
        const bool full = heap_caps_get_free_size(MALLOC_CAP_8BIT) < 6000;
        if (n > 0 && !full) {
          text[n] = 0;
          int all = 0;
          ioctl(fd, FIONREAD, &all);
          const bool request = !strncmp(text, "GET ", 4) || !strncmp(text, "HEAD ", 5) || !strncmp(text, "POST ", 5);
          if (request && (strstr(text, "\r\n\r\n") || (since > 100 && all > n) || n == sizeof(text) - 1)) {
            WebServer::handleClient();
            return;
          }
          if (request && since < 1000) return;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && !full && since < 1000) {
          return;                                                   // Nothing yet
        }
        _currentClient.stop();
        _currentClient = NetworkClient();
        _currentStatus = HC_NONE;
        return;
      }
      WebServer::handleClient();
    }
};

#endif
