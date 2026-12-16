#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include "esp_err.h"
#include "esp_http_server.h"

/**
 * @brief Start the HTTP server.
 *
 * @return httpd_handle_t Handle to the server, or NULL on failure.
 */
httpd_handle_t start_webserver(void);

/**
 * @brief Stop the HTTP server.
 *
 */
void stop_webserver(void);

/**
 * @brief Get current WiFi mode
 *
 * @return WiFi mode string ("ap" or "sta")
 */
const char* get_wifi_mode(void);

/**
 * @brief Get current WiFi status
 *
 * @return WiFi status string
 */
const char* get_wifi_status(void);

#endif // WEB_SERVER_H
