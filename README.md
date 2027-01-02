# QuasarApp Heart

# ![QuasarApp Heart](res/Banner_Web.png)

QuasarApp Heart - it is base backend for C++/Qt projects. This library support work with databases and work with lite network requests.

## Futures 
This library consists of two levels (AbstractNode level and DataBaseNode level).

- [X] Support ssl sockets
- [X] Support initialize database
- [X] Support work in database


## Build and Include
### For cmake projects
 
 * cd yourRepo
 * git submodule add https://github.com/QuasarApp/Heart.git # add the repository of Heart into your repo like submodule
 * git submodule update --init --recursive
 * Include in your CMakeLists.txt file the main CMakeLists.txt file of Heart library
 
     ```cmake
     add_subdirectory(Heart)
     ```
     
 * link the Heart library to your target
     ```cmake
     target_link_libraries(yourLib PUBLIC Heart)
     ```
 * rebuild your project



## Usage

Create a own package class and override some basic methods.

```cpp

class MyPackage: public QH::AbstractData
{
public:
    MyPackage();

    // override this method for validation your package class
    bool isValid() const {
        return AbstractData::isValid();
    };                     

    // your data for for server of client
    std::string _data = "";

protected:
    // StreamBase interface override this methods for serialization your package
    QDataStream &fromStream(QDataStream &stream) {
        stream >> _data;
        return stream;
    }
    QDataStream &toStream(QDataStream &stream) const {
        stream << _data;
        return stream;
    }

};
```

Create your parser api class. 

```cpp
*
* class MyParser: public QH::iParser {
   public:
       MyParser(QH::AbstractNode* parentNode): QH::iParser(parentNode) {
           registerPackageType<MyPackage>();
           data = new BigPackage();
   }

   // iParser interface
   public:

   // override this method for processed received data.
   ParserResult parsePackage(const Package &pkg,
                             const AbstractNodeInfo *sender) {

       auto parentResult = AbstractNode::parsePackage(pkg, sender);
       if (parentResult != ParserResult::NotProcessed) {
           return parentResult;
       }

       auto result = commandHandler<MyPackage>(this, &MyClass::processMyPackage, pkg, sender, pkgHeader);
       if (result != QH::ParserResult::NotProcessed) {
           return result;
       }

       return ParserResult::NotProcessed;
   }

   bool processMyPackage(const QSharedPointer<MyPackage> &cardrequest,
                         const QH::AbstractNodeInfo *sender, const QH::Header &hdr) {

       BaseId requesterId = getSender(sender, &cardrequest);

       if (!cardrequest.isValid()) {
           badRequest(sender->networkAddress(), hdr);
           return ParserResult::Error;
       }

       cardrequest._data = "response for client "

       // response only for servers.
       if (nodeType() == QH::AbstractNode::NodeType::Server)
           sendData(cardrequest, sender->networkAddress(), &pkg.hdr);

       return ParserResult::Processed;
   }

   // This version of the parser (any digital value.) .
   int version() const override {return 0;};
   QString parserId() const override {return "MyParser";};

   };
```

Create a server class and add supported parsers to work with packages.
```cpp
class TestingServer: public QH::AbstractNode {
Q_OBJECT
public:
    TestingServer() {
        addApiParser<MyParser>();
    }

    QH::AbstractNode::NodeType nodeType() const override {
        return QH::AbstractNode::NodeType::Server;
    }
};
```

Create a client class and add supported parsers to work with packages.

```cpp

class TestingClient: public QH::AbstractNode {

public:
    TestingClient() {
        addApiParser<MyParser>();
    }

    QH::AbstractNode::NodeType nodeType() const override {
        return QH::AbstractNode::NodeType::Client;
    }
};
```
## UDP stream transport (issue #272, M2)

The UDP path uses the same Heart interfaces as the TCP path, not
parallel ones:

- `QH::StreamPacket` (`PKG::AbstractData`, hence `StreamBase`) - the §3.4.1 datagram framing:
  magic `0x4543`, version, channel (`QH::StreamChannel`), session,
  per-(session, channel) sequence, `payloadCommand` (the wire `cmd`, a
  `QH_PACKAGE` hash16), crc16, payload and a 2-byte fragment tail. `maxPayload() == 1182`
  (1200 - 16 header - 2 frag); `split()` / `reassemble()` cut and
  rebuild fragmented payloads; `split()` rejects a payload needing more
  fragments than the 16-bit frag field can number (`maxSplitPayload()`).
  `QH_PACKAGE("StreamPacket")` supplies the
  AbstractData command interface.
- `QH::StreamPacketParser` (`iParser`) - the UDP package parser, constructed
  with its owning `AbstractNode` just like a TCP parser. It reuses
  `registerPackageType<T>()` / `genPackage()` / `checkCommand()` and the
  node's `prepareData()` / `parsePackage()` pipeline; register it with
  `addApiParser()` and handle the node's `dataReceived()` signal.
- `QH::StreamUdpSocket` (`DataSender`) - one `QUdpSocket` on a caller
  provided IO thread, dispatched through `DataSender`/`Async::asyncLauncher()`.
  Datagram writes go through `DataSender::sendDatagram()` and report the
  actual `writeDatagram()` result. Only the Meta channel is reliable
  (ack + retransmits); Snapshot, Input and Chat are fire-and-forget,
  in-order, latest-wins. `sendData()` / `sendPackage()` return 0 on failure;
  received datagrams arrive as `packetReceived()`.
- `QH::StreamNode`, `QH::StreamClient` and `QH::StreamServer` (`AbstractNode`)
  - the node-level UDP adapter. `StreamServer::run()` binds a UDP endpoint,
    `StreamClient::addNode()` / `connectTo()` connect a client, and both use
    the normal `sendData()` / `stop()` node lifecycle. Received packages are
    prepared and dispatched through the registered Heart parsers; the node
    emits `dataReceived()` with the effective UDP session id.
  The state-reading socket getters are thread-safe (atomic counters; the
  relay and local-address state is read on the IO thread). Fragment
  reassembly is bounded per group (bytes / fragment count) with
  inactivity eviction. Relay mode (`setRelay()`) applies version 2 and
  the relay session consistently to sends, broadcasts and acks.

For more information, see our QuasarApp Heart [documentation](https://quasarapp.github.io/Heart/) and the [API reference](https://quasarapp.github.io/Heart/api/).
