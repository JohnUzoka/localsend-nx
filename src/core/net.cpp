#include "core/net.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <netdb.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/pem.h>
#include <mbedtls/sha256.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include "core/util.hpp"

namespace ls
{

namespace
{
    std::string tlsError(const char* step, int code)
    {
        char text[160];
        mbedtls_strerror(code, text, sizeof(text));
        char line[256];
        std::snprintf(line, sizeof(line), "%s: %s (-0x%04X)", step, text, unsigned(-code));
        return line;
    }

    // Peers use self-signed certificates: accept any and identify them by fingerprint instead.
    int acceptAnyCert(void*, mbedtls_x509_crt*, int, uint32_t* flags)
    {
        *flags = 0;
        return 0;
    }

    const char* alpnProtocols[] = { "http/1.1", nullptr };

    int bioSend(void* context, const unsigned char* data, size_t length)
    {
        const int fd = *static_cast<int*>(context);
        const ssize_t sent = ::send(fd, data, length, 0);
        if (sent >= 0)
            return int(sent);
        return errno == EINTR ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_NET_SEND_FAILED;
    }

    int bioRecv(void* context, unsigned char* data, size_t length)
    {
        const int fd = *static_cast<int*>(context);
        const ssize_t received = ::recv(fd, data, length, 0);
        if (received >= 0)
            return int(received);
        return errno == EINTR ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_NET_RECV_FAILED;
    }
} // namespace

std::string certFingerprint(const mbedtls_x509_crt* cert)
{
    unsigned char hash[32];
    mbedtls_sha256_ret(cert->raw.p, cert->raw.len, hash, 0);
    return hex(hash, sizeof(hash));
}

Identity::Identity()
{
    mbedtls_pk_init(&key_);
    mbedtls_pk_init(&lockedKey_);
    mbedtls_x509_crt_init(&cert_);
    mbedtls_ssl_config_init(&server_);
    mbedtls_ssl_config_init(&client_);
}

Identity::~Identity()
{
    mbedtls_ssl_config_free(&client_);
    mbedtls_ssl_config_free(&server_);
    mbedtls_x509_crt_free(&cert_);
    mbedtls_pk_free(&lockedKey_);
    mbedtls_pk_free(&key_);
}

int Identity::lockedDecrypt(void* identity, int mode, size_t* length, const unsigned char* input, unsigned char* output, size_t limit)
{
    auto* self = static_cast<Identity*>(identity);
    std::lock_guard<std::mutex> guard(self->keyLock_);
    return mbedtls_rsa_pkcs1_decrypt(mbedtls_pk_rsa(self->key_), rng, nullptr, mode, length, input, output, limit);
}

int Identity::lockedSign(void* identity, int (*rng)(void*, unsigned char*, size_t), void* rngState, int mode,
    mbedtls_md_type_t hash, unsigned int hashLength, const unsigned char* digest, unsigned char* signature)
{
    auto* self = static_cast<Identity*>(identity);
    std::lock_guard<std::mutex> guard(self->keyLock_);
    return mbedtls_rsa_pkcs1_sign(mbedtls_pk_rsa(self->key_), rng, rngState, mode, hash, hashLength, digest, signature);
}

size_t Identity::keyLength(void* identity) { return mbedtls_rsa_get_len(mbedtls_pk_rsa(static_cast<Identity*>(identity)->key_)); }

bool Identity::loadOrCreate(const std::string& dir, std::string& error)
{
    std::string keyPem, certPem;
    const std::string keyPath = dir + "/key.pem", certPath = dir + "/cert.pem";
    if (readFile(keyPath, keyPem) && readFile(certPath, certPem) &&
        mbedtls_pk_parse_key(&key_, reinterpret_cast<const unsigned char*>(keyPem.c_str()), keyPem.size() + 1, nullptr, 0) == 0 &&
        mbedtls_x509_crt_parse(&cert_, reinterpret_cast<const unsigned char*>(certPem.c_str()), certPem.size() + 1) == 0)
    {
        fingerprint_ = certFingerprint(&cert_);
        log("identity: loaded, fingerprint %s", fingerprint_.c_str());
        return setUpConfigs(error);
    }

    // Missing or unreadable: start over.
    mbedtls_pk_free(&key_);
    mbedtls_pk_init(&key_);
    mbedtls_x509_crt_free(&cert_);
    mbedtls_x509_crt_init(&cert_);
    log("identity: generating a new key");
    if (!create(error))
        return false;

    unsigned char buffer[8192];
    if (int code = mbedtls_pk_write_key_pem(&key_, buffer, sizeof(buffer)))
    {
        error = tlsError("writing the key", code);
        return false;
    }
    keyPem = reinterpret_cast<const char*>(buffer);
    // cert_ holds the DER; PEM is base64 of it between the usual lines.
    size_t written = 0;
    if (int code = mbedtls_pem_write_buffer("-----BEGIN CERTIFICATE-----\n", "-----END CERTIFICATE-----\n", cert_.raw.p,
            cert_.raw.len, buffer, sizeof(buffer), &written))
    {
        error = tlsError("writing the certificate", code);
        return false;
    }
    certPem = reinterpret_cast<const char*>(buffer);
    if (!makeDirs(dir) || !writeFile(keyPath, keyPem) || !writeFile(certPath, certPem))
        log("identity: could not save to %s; a new one is made next time", dir.c_str());
    log("identity: created, fingerprint %s", fingerprint_.c_str());
    return setUpConfigs(error);
}

bool Identity::create(std::string& error)
{
    int code = mbedtls_pk_setup(&key_, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA));
    if (code == 0)
        code = mbedtls_rsa_gen_key(mbedtls_pk_rsa(key_), rng, nullptr, 2048, 65537);
    if (code)
    {
        error = tlsError("generating the key", code);
        return false;
    }

    mbedtls_x509write_cert writer;
    mbedtls_x509write_crt_init(&writer);
    mbedtls_mpi serial;
    mbedtls_mpi_init(&serial);
    unsigned char serialBytes[16];
    randomBytes(serialBytes, sizeof(serialBytes));
    serialBytes[0] &= 0x7F; // positive
    serialBytes[0] |= 0x01; // no leading zero byte

    // X.509 v3 (rustls' webpki refuses older ones), CN=LocalSend User like the official app, no extensions. Valid
    // from 2000 on so a console with an unset clock still accepts it, until 2099.
    mbedtls_x509write_crt_set_version(&writer, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&writer, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&writer, &key_);
    mbedtls_x509write_crt_set_issuer_key(&writer, &key_);
    code = mbedtls_mpi_read_binary(&serial, serialBytes, sizeof(serialBytes));
    if (code == 0)
        code = mbedtls_x509write_crt_set_serial(&writer, &serial);
    if (code == 0)
        code = mbedtls_x509write_crt_set_subject_name(&writer, "CN=LocalSend User");
    if (code == 0)
        code = mbedtls_x509write_crt_set_issuer_name(&writer, "CN=LocalSend User");
    if (code == 0)
        code = mbedtls_x509write_crt_set_validity(&writer, "20000101000000", "20991231235959");

    // mbedtls_x509write_crt_der writes at the end of the buffer and returns the length.
    static unsigned char der[4096];
    int length = code ? code : mbedtls_x509write_crt_der(&writer, der, sizeof(der), rng, nullptr);
    mbedtls_mpi_free(&serial);
    mbedtls_x509write_crt_free(&writer);
    if (length < 0)
    {
        error = tlsError("making the certificate", length);
        return false;
    }
    code = mbedtls_x509_crt_parse_der(&cert_, der + sizeof(der) - length, size_t(length));
    if (code)
    {
        error = tlsError("reading the new certificate", code);
        return false;
    }
    fingerprint_ = certFingerprint(&cert_);
    return true;
}

bool Identity::setUpConfigs(std::string& error)
{
    if (int code = mbedtls_pk_setup_rsa_alt(&lockedKey_, this, lockedDecrypt, lockedSign, keyLength))
    {
        error = tlsError("setting up the key", code);
        return false;
    }
    for (int endpoint : { MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_IS_CLIENT })
    {
        mbedtls_ssl_config* config = endpoint == MBEDTLS_SSL_IS_SERVER ? &server_ : &client_;
        int code = mbedtls_ssl_config_defaults(config, endpoint, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
        if (code == 0)
            code = mbedtls_ssl_conf_own_cert(config, &cert_, &lockedKey_);
        if (code == 0)
            code = mbedtls_ssl_conf_alpn_protocols(config, alpnProtocols);
        if (code)
        {
            error = tlsError("setting up TLS", code);
            return false;
        }
        mbedtls_ssl_conf_rng(config, rng, nullptr);
        mbedtls_ssl_conf_min_version(config, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);
        // Optional: the server asks every client for a certificate (the official app requires one from us), and
        // takes clients without one (older apps). The certificate list is only the hint sent with the request.
        mbedtls_ssl_conf_authmode(config, MBEDTLS_SSL_VERIFY_OPTIONAL);
        mbedtls_ssl_conf_ca_chain(config, &cert_, nullptr);
        mbedtls_ssl_conf_verify(config, acceptAnyCert, nullptr);
    }
    return true;
}

Conn::Conn(int fd)
    : fd_(fd)
{
    mbedtls_ssl_init(&ssl_);
}

Conn::~Conn()
{
    if (tls_)
        mbedtls_ssl_close_notify(&ssl_);
    mbedtls_ssl_free(&ssl_);
    if (fd_ >= 0)
        ::close(fd_);
}

bool Conn::startTls(mbedtls_ssl_config* config, std::string& error, const std::string& hostname)
{
    int setup = mbedtls_ssl_setup(&ssl_, config);
    if (setup == 0 && !hostname.empty())
        setup = mbedtls_ssl_set_hostname(&ssl_, hostname.c_str());
    if (setup)
    {
        error = tlsError("TLS setup", setup);
        return false;
    }
    mbedtls_ssl_set_bio(&ssl_, &fd_, bioSend, bioRecv, nullptr);
    int code;
    while ((code = mbedtls_ssl_handshake(&ssl_)) != 0)
    {
        if (code != MBEDTLS_ERR_SSL_WANT_READ && code != MBEDTLS_ERR_SSL_WANT_WRITE)
        {
            error = tlsError("TLS handshake", code);
            return false;
        }
    }
    tls_ = true;
    return true;
}

long Conn::read(void* buffer, size_t length)
{
    if (tls_)
    {
        for (;;)
        {
            const int code = mbedtls_ssl_read(&ssl_, static_cast<unsigned char*>(buffer), length);
            if (code == MBEDTLS_ERR_SSL_WANT_READ || code == MBEDTLS_ERR_SSL_WANT_WRITE)
                continue;
            if (code == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
                return 0;
            return code;
        }
    }
    for (;;)
    {
        const ssize_t received = ::recv(fd_, buffer, length, 0);
        if (received < 0 && errno == EINTR)
            continue;
        return long(received);
    }
}

bool Conn::writeAll(const void* data, size_t length)
{
    const unsigned char* bytes = static_cast<const unsigned char*>(data);
    while (length > 0)
    {
        long written;
        if (tls_)
        {
            written = mbedtls_ssl_write(&ssl_, bytes, length);
            if (written == MBEDTLS_ERR_SSL_WANT_READ || written == MBEDTLS_ERR_SSL_WANT_WRITE)
                continue;
        }
        else
        {
            written = long(::send(fd_, bytes, length, 0));
            if (written < 0 && errno == EINTR)
                continue;
        }
        if (written <= 0)
            return false;
        bytes += written;
        length -= size_t(written);
    }
    return true;
}

void Conn::setTimeout(int milliseconds)
{
    timeval timeout;
    timeout.tv_sec  = milliseconds / 1000;
    timeout.tv_usec = (milliseconds % 1000) * 1000;
    ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    ::setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
}

bool Conn::peerActive()
{
    pollfd entry {};
    entry.fd     = fd_;
    entry.events = POLLIN;
    return ::poll(&entry, 1, 0) > 0 && (entry.revents & (POLLIN | POLLHUP | POLLERR));
}

void Conn::abort() { ::shutdown(fd_, SHUT_RDWR); }

std::string Conn::peerFingerprint() const
{
    if (!tls_)
        return "";
    const mbedtls_x509_crt* cert = mbedtls_ssl_get_peer_cert(&ssl_);
    return cert ? certFingerprint(cert) : "";
}

namespace
{
    std::unique_ptr<Conn> connectTcp(const std::string& ip, uint16_t port, int timeoutMs, std::string& error)
    {
        sockaddr_in address {};
        address.sin_family = AF_INET;
        address.sin_port   = htons(port);
        if (::inet_pton(AF_INET, ip.c_str(), &address.sin_addr) != 1)
        {
            error = "bad address " + ip;
            return nullptr;
        }
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0)
        {
            error = std::string("socket: ") + std::strerror(errno);
            return nullptr;
        }
        auto conn = std::make_unique<Conn>(fd);
        conn->setPeerIp(ip);

        // Non-blocking only for the connect, so it can time out.
        const int flags = ::fcntl(fd, F_GETFL, 0);
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
        {
            if (errno != EINPROGRESS)
            {
                error = std::string("connect: ") + std::strerror(errno);
                return nullptr;
            }
            pollfd entry {};
            entry.fd     = fd;
            entry.events = POLLOUT;
            if (::poll(&entry, 1, timeoutMs) <= 0)
            {
                error = "connect: timed out";
                return nullptr;
            }
            int socketError     = 0;
            socklen_t errorSize = sizeof(socketError);
            ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &socketError, &errorSize);
            if (socketError != 0)
            {
                error = std::string("connect: ") + std::strerror(socketError);
                return nullptr;
            }
        }
        ::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
        conn->setTimeout(15000); // for the handshake; callers set their own afterwards
        return conn;
    }

    struct WebTls
    {
        mbedtls_x509_crt authorities;
        mbedtls_ssl_config config;
        bool ready = false;
        WebTls()
        {
            mbedtls_x509_crt_init(&authorities);
            mbedtls_ssl_config_init(&config);
        }
        ~WebTls()
        {
            mbedtls_ssl_config_free(&config);
            mbedtls_x509_crt_free(&authorities);
        }
    };

    WebTls& webTls()
    {
        static WebTls instance;
        return instance;
    }
} // namespace

std::unique_ptr<Conn> connectTo(Identity& identity, const std::string& ip, uint16_t port, bool https,
    const std::string& pin, int timeoutMs, std::string& error)
{
    auto conn = connectTcp(ip, port, timeoutMs, error);
    if (conn && https)
    {
        if (!conn->startTls(identity.clientConfig(), error))
            return nullptr;
        if (!pin.empty() && toLower(conn->peerFingerprint()) != toLower(pin))
        {
            error = "the device's certificate does not match its fingerprint";
            return nullptr;
        }
    }
    return conn;
}

bool setWebCertificates(const std::string& caPath, std::string& error)
{
    WebTls& web = webTls();
    if (web.ready)
        return true;
    std::string bundle;
    if (!readFile(caPath, bundle))
    {
        error = "no certificate list at " + caPath;
        return false;
    }
    // A positive result counts certificates mbedtls could not read; the rest still count.
    int code = mbedtls_x509_crt_parse(&web.authorities, reinterpret_cast<const unsigned char*>(bundle.c_str()), bundle.size() + 1);
    if (code >= 0)
        code = mbedtls_ssl_config_defaults(&web.config, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (code < 0)
    {
        error = tlsError("reading the certificate list", code);
        return false;
    }
    mbedtls_ssl_conf_rng(&web.config, rng, nullptr);
    mbedtls_ssl_conf_min_version(&web.config, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);
    mbedtls_ssl_conf_authmode(&web.config, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&web.config, &web.authorities, nullptr);
    web.ready = true;
    return true;
}

std::unique_ptr<Conn> connectHost(const std::string& host, uint16_t port, int timeoutMs, std::string& error)
{
    if (!webTls().ready)
    {
        error = "no certificate list";
        return nullptr;
    }
    addrinfo hints {};
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found   = nullptr;
    if (::getaddrinfo(host.c_str(), nullptr, &hints, &found) != 0 || !found)
    {
        error = "can't find " + host;
        return nullptr;
    }
    char ip[INET_ADDRSTRLEN] = {};
    ::inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(found->ai_addr)->sin_addr, ip, sizeof(ip));
    ::freeaddrinfo(found);
    auto conn = connectTcp(ip, port, timeoutMs, error);
    if (conn && !conn->startTls(&webTls().config, error, host))
        return nullptr;
    return conn;
}

void CancelToken::cancel()
{
    cancelled_ = true;
    std::lock_guard<std::mutex> guard(lock_);
    if (conn_)
        conn_->abort();
}

void CancelToken::attach(Conn* conn)
{
    std::lock_guard<std::mutex> guard(lock_);
    conn_ = conn;
    if (conn_ && cancelled_)
        conn_->abort();
}

std::string localIp()
{
    in_addr address {};
#ifdef __SWITCH__
    u32 ip = 0;
    if (R_FAILED(nifmGetCurrentIpAddress(&ip)) || ip == 0)
        return "";
    address.s_addr = ip;
#else
    // The address a datagram to the LocalSend group would leave from; connecting a UDP socket sends nothing.
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return "";
    sockaddr_in target {};
    target.sin_family      = AF_INET;
    target.sin_port        = htons(53317);
    target.sin_addr.s_addr = htonl(0x08080808);
    sockaddr_in local {};
    socklen_t size = sizeof(local);
    const bool ok  = ::connect(fd, reinterpret_cast<sockaddr*>(&target), sizeof(target)) == 0 &&
        ::getsockname(fd, reinterpret_cast<sockaddr*>(&local), &size) == 0;
    ::close(fd);
    if (!ok)
        return "";
    address = local.sin_addr;
#endif
    char text[INET_ADDRSTRLEN] = {};
    ::inet_ntop(AF_INET, &address, text, sizeof(text));
    return text;
}

} // namespace ls
