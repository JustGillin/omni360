#ifndef DNS_H
#define DNS_H

bool ResolveDNS(const char *domain, char *resolvedIP, int ipBufferSize);

// The same, saying why a lookup failed - the speed test's connection check.
// A name the DNS server says doesn't exist is what DashLaunch's liveblock and
// livestrong answer for the hosts they block.
enum DnsResult
{
    DNS_RESOLVED,
    DNS_NO_SUCH_NAME, // the server says there's no such name (or it's blocked)
    DNS_NO_ANSWER,    // nothing back in 5 seconds
    DNS_FAILED        // any other failure, or the network isn't up
};
DnsResult ResolveDNSWhy(const char *domain, char *resolvedIP, int ipBufferSize);

// The DNS server said this name doesn't exist, earlier this session - what
// DashLaunch's livestrong answers for Xbox Live's hosts. Asking again only
// fails again, so callers skip the request, its retries and its log line;
// the name's first failure was logged once already.
bool DnsNameBlocked(const char *domain);

// The same for a URL's host: "http://download.xbox.com/..." and the like.
bool UrlHostBlocked(const char *url);

int searchDnsCache(const char *domain, char *ip, int ipSize);

// Writes the console's network as this app sees it to the log, once: the
// cable's link, the IP address and how it was got, whether there's a gateway
// and DNS servers, and the console's clock - which HTTPS checks certificates
// against, so a wrong one fails every secure connection while plain HTTP
// still works. Waits up to a few seconds for an address, on a thread of its
// own, so it doesn't hold up starting.
void LogNetworkStatus();

// Starts the network stack once, at start, before anything connects, and
// keeps it up until the app exits. Each request still starts and stops it
// around itself, but then only counts up and down from here, rather than
// taking it down under another request running at the same time.
void StartNetwork();

#endif
