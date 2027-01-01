#ifndef TPLINK_KASA_TPLINKCONNECTOR_H
#define TPLINK_KASA_TPLINKCONNECTOR_H

#include <string>
#include <stdint.h>

#define TP_LINK_INITIALIZATION_VECTOR 171

#define UDP_TPLINK_PORT         9999    // Legacy devices: discovery and control ("XOR" protocol)
#define UDP_TPLINK_AUTH_PORT    20002   // Newer firmware: discovery only. Control is authenticated, over HTTP.

class TPLinkConnector {

public:
    ~TPLinkConnector();

    void discover();

    void init_udp();

    void send_payload(uint32_t host_ip, const std::string payload, bool include_size);
    void broadcast_payload(std::string payload, bool include_size);
    std::string receive_udp();
    std::string receive_udp(uint32_t *udp_ip);

    // Receive a packet as sent (i.e. without decrypting it), along with where it came from.
    // Returns false if there was nothing waiting. udp_port is in host order.
    bool receive_raw(std::string &packet, uint32_t *udp_ip, uint16_t *udp_port);

// private:
    static std::string encrypt(std::string unencr, bool include_size);
    static std::string decrypt(std::string encr);

private:
    int _sock_fd = -1;

};


#endif //TPLINK_KASA_TPLINKCONNECTOR_H
