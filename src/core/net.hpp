#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

namespace ls
{

// This device's TLS identity: an RSA-2048 key and a self-signed certificate, the same kind the official app makes.
// Peers know a device by the uppercase-hex SHA-256 of its certificate (DER), so it is kept across runs.
class Identity
{
  public:
    Identity();
    ~Identity();
    Identity(const Identity&)            = delete;
    Identity& operator=(const Identity&) = delete;

    // Reads key.pem and cert.pem from `dir`, or makes and saves new ones (a few seconds on a Switch).
    bool loadOrCreate(const std::string& dir, std::string& error);

    const std::string& fingerprint() const { return fingerprint_; }

    // TLS settings for both directions. Peers present self-signed certificates, so none is checked against an
    // authority: the client pins the server's fingerprint, and the server reads the client's to know who it is.
    mbedtls_ssl_config* serverConfig() { return &server_; }
    mbedtls_ssl_config* clientConfig() { return &client_; }

  private:
    bool create(std::string& error);
    bool setUpConfigs(std::string& error);
    // mbedtls RSA contexts are not thread-safe (blinding values change on every private operation), and the server
    // and client sign with the same key on different threads: TLS uses lockedKey_, which goes through keyLock_.
    static int lockedDecrypt(void* identity, int mode, size_t* length, const unsigned char* input, unsigned char* output, size_t limit);
    static int lockedSign(void* identity, int (*rng)(void*, unsigned char*, size_t), void* rngState, int mode,
        mbedtls_md_type_t hash, unsigned int hashLength, const unsigned char* digest, unsigned char* signature);
    static size_t keyLength(void* identity);

    mbedtls_pk_context key_;
    mbedtls_pk_context lockedKey_;
    std::mutex keyLock_;
    mbedtls_x509_crt cert_;
    mbedtls_ssl_config server_;
    mbedtls_ssl_config client_;
    std::string fingerprint_;
};

// The uppercase-hex SHA-256 of a certificate's DER bytes.
std::string certFingerprint(const mbedtls_x509_crt* cert);

// A TCP connection, plain or TLS.
class Conn
{
  public:
    explicit Conn(int fd);
    ~Conn();
    Conn(const Conn&)            = delete;
    Conn& operator=(const Conn&) = delete;

    // Runs the TLS handshake in the given role. On success every read and write goes through TLS. A `hostname` is sent
    // (SNI) and, with a config that checks certificates, must match the server's.
    bool startTls(mbedtls_ssl_config* config, std::string& error, const std::string& hostname = "");

    // >0: bytes read; 0: the peer closed; <0: error or timeout.
    long read(void* buffer, size_t length);
    bool writeAll(const void* data, size_t length);
    bool writeAll(const std::string& data) { return writeAll(data.data(), data.size()); }

    // Read and write timeouts.
    void setTimeout(int milliseconds);
    // True when the peer sent something or closed the connection; used to notice a sender that gave up while we
    // wait for the user.
    bool peerActive();
    // Unblocks a read or write running on another thread; the connection is unusable afterwards.
    void abort();

    bool isTls() const { return tls_; }
    // The peer's certificate fingerprint over TLS, "" without one.
    std::string peerFingerprint() const;
    const std::string& peerIp() const { return peerIp_; }
    void setPeerIp(std::string ip) { peerIp_ = std::move(ip); }

  private:
    int fd_;
    bool tls_ = false;
    mbedtls_ssl_context ssl_;
    std::string peerIp_;
};

// Connects within `timeoutMs`, then runs the TLS handshake when `https`. A non-empty `pin` must match the server's
// certificate fingerprint.
std::unique_ptr<Conn> connectTo(Identity& identity, const std::string& ip, uint16_t port, bool https,
    const std::string& pin, int timeoutMs, std::string& error);

// Web servers (GitHub): certificates are checked against the CA bundle at `caPath` and the host name. Call once, before
// connectHost.
bool setWebCertificates(const std::string& caPath, std::string& error);
std::unique_ptr<Conn> connectHost(const std::string& host, uint16_t port, int timeoutMs, std::string& error);

// Lets another thread stop a running request: cancel() marks it and aborts the connection in use.
class CancelToken
{
  public:
    void cancel();
    bool cancelled() const { return cancelled_; }
    // Registers the connection that cancel() must abort; nullptr when it is done with.
    void attach(Conn* conn);

  private:
    std::atomic<bool> cancelled_ { false };
    std::mutex lock_;
    Conn* conn_ = nullptr;
};

// The IPv4 address of the network interface in use, "" when there is none.
std::string localIp();

} // namespace ls
