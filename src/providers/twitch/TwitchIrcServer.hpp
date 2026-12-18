// SPDX-FileCopyrightText: 2018 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "common/Atomic.hpp"
#include "common/Channel.hpp"
#include "common/Common.hpp"
#include "providers/irc/IrcConnection2.hpp"
#include "providers/twitch/ChatColorCycler.hpp"
#include "providers/twitch/TwitchReadConnectionPool.hpp"
#include "util/CancellationToken.hpp"
#include "util/RatelimitBucket.hpp"

#include <IrcMessage>
#include <QColor>
#include <pajlada/signals/signal.hpp>
#include <pajlada/signals/signalholder.hpp>

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <vector>

namespace chatterino {

class Settings;
class Paths;
class TwitchChannel;
class BttvEmotes;
class FfzEmotes;
class SeventvEmotes;
class RatelimitBucket;
class BttvLiveUpdates;
class SeventvEventAPI;

/// One color of the rainbow cycle / custom palette.
struct RainbowPaletteEntry {
    QString apiColor;  // what is sent to Twitch: a named color or #rrggbb
    QColor display;    // what it looks like (used by the settings preview)
};

class ITwitchIrcServer
{
public:
    ITwitchIrcServer() = default;
    virtual ~ITwitchIrcServer() = default;
    ITwitchIrcServer(const ITwitchIrcServer &) = delete;
    ITwitchIrcServer(ITwitchIrcServer &&) = delete;
    ITwitchIrcServer &operator=(const ITwitchIrcServer &) = delete;
    ITwitchIrcServer &operator=(ITwitchIrcServer &&) = delete;

    virtual void connect() = 0;

    virtual void sendMessage(const QString &channelName,
                             const QString &message) = 0;
    virtual void sendRawMessage(const QString &rawMessage) = 0;

    virtual ChannelPtr getOrAddChannel(const QString &dirtyChannelName) = 0;
    virtual ChannelPtr getOrAddAnonymousChannel(
        const QString &dirtyChannelName) = 0;
    virtual ChannelPtr getChannelOrEmpty(const QString &dirtyChannelName) = 0;
    virtual ChannelPtr getAnonymousChannelOrEmpty(
        const QString &dirtyChannelName) = 0;
    virtual void reconnectAnonymousChannels() = 0;

    virtual void addFakeMessage(const QString &data) = 0;

    virtual void addGlobalSystemMessage(const QString &messageText) = 0;

    virtual void forEachChannel(std::function<void(ChannelPtr)> func) = 0;

    virtual void forEachChannelAndSpecialChannels(
        std::function<void(ChannelPtr)> func) = 0;

    virtual std::shared_ptr<Channel> getChannelOrEmptyByID(
        const QString &channelID) = 0;

    virtual void dropSeventvChannel(const QString &userID,
                                    const QString &emoteSetID) = 0;

    virtual const IndirectChannel &getWatchingChannel() const = 0;
    virtual void setWatchingChannel(ChannelPtr newWatchingChannel) = 0;
    virtual ChannelPtr getWhispersChannel() const = 0;
    virtual ChannelPtr getMentionsChannel() const = 0;
    virtual ChannelPtr getLiveChannel() const = 0;
    virtual ChannelPtr getAutomodChannel() const = 0;

    virtual QString getLastUserThatWhisperedMe() const = 0;
    virtual void setLastUserThatWhisperedMe(const QString &user) = 0;

    virtual void initEventAPIs(BttvLiveUpdates *bttvLiveUpdates,
                               SeventvEventAPI *seventvEventAPI) = 0;

    virtual bool isModeratorIn(const QString &broadcasterLogin) const = 0;

    // Update this interface with TwitchIrcServer methods as needed
};

class TwitchIrcServer final : public ITwitchIrcServer, public QObject
{
public:
    enum class ConnectionType {
        Read,
        Write,
        AnonymousRead,
    };

    TwitchIrcServer();
    ~TwitchIrcServer() override = default;

    TwitchIrcServer(const TwitchIrcServer &) = delete;
    TwitchIrcServer(TwitchIrcServer &&) = delete;
    TwitchIrcServer &operator=(const TwitchIrcServer &) = delete;
    TwitchIrcServer &operator=(TwitchIrcServer &&) = delete;

    void initialize();

    void aboutToQuit();

    void forEachChannelAndSpecialChannels(
        std::function<void(ChannelPtr)> func) override;

    std::shared_ptr<Channel> getChannelOrEmptyByID(
        const QString &channelID) override;

    void reloadAllBTTVChannelEmotes();
    void reloadAllFFZChannelEmotes();
    void reloadAllSevenTVChannelEmotes();

    /** Calls `func` with all twitch channels that have `emoteSetId` added. */
    void forEachSeventvEmoteSet(const QString &emoteSetId,
                                std::function<void(TwitchChannel &)> func);
    /** Calls `func` with all twitch channels where the seventv-user-id is `userId`. */
    void forEachSeventvUser(const QString &userId,
                            std::function<void(TwitchChannel &)> func);
    /**
     * Checks if any channel still needs this `userID` or `emoteSetID`.
     * If not, it unsubscribes from the respective messages.
     *
     * It's currently not possible to share emote sets among users,
     * but it's a commonly requested feature.
     */
    void dropSeventvChannel(const QString &userID,
                            const QString &emoteSetID) override;

    void addFakeMessage(const QString &data) override;

    void addGlobalSystemMessage(const QString &messageText) override;

    // iteration
    void forEachChannel(std::function<void(ChannelPtr)> func) override;

    void connect() override;
    void disconnect();

    void sendMessage(const QString &channelName,
                     const QString &message) override;
    void sendRawMessage(const QString &rawMessage) override;

    ChannelPtr getOrAddChannel(const QString &dirtyChannelName) override;
    ChannelPtr getOrAddAnonymousChannel(
        const QString &dirtyChannelName) override;

    ChannelPtr getChannelOrEmpty(const QString &dirtyChannelName) override;
    ChannelPtr getAnonymousChannelOrEmpty(
        const QString &dirtyChannelName) override;
    void reconnectAnonymousChannels() override;

    bool isModeratorIn(const QString &broadcasterLogin) const override;

    /// The 15 named colors every Twitch user can use, in rainbow order.
    static const std::vector<RainbowPaletteEntry> &namedRainbowColors();

    /// Parses a comma separated color list ("red, #ff8800, dodger_blue").
    /// Hex colors are only accepted if `allowHex` is true. `skipped` receives
    /// the number of ignored entries.
    static std::vector<RainbowPaletteEntry> parseRainbowPalette(
        const QString &text, bool allowHex, int *skipped = nullptr);

    /// The color `position` messages into a blended palette cycle: each color
    /// fades into the next one over `stepsPerColor` messages, wrapping around
    /// at the end. One full cycle is palette.size() * stepsPerColor messages.
    static QColor blendedPaletteColor(
        const std::vector<RainbowPaletteEntry> &palette, int stepsPerColor,
        int position);

private:
    Atomic<QString> lastUserThatWhisperedMe;

    const ChannelPtr whispersChannel;
    const ChannelPtr mentionsChannel;
    const ChannelPtr liveChannel;
    const ChannelPtr automodChannel;
    IndirectChannel watchingChannel;

public:
    const IndirectChannel &getWatchingChannel() const override;
    void setWatchingChannel(ChannelPtr newWatchingChannel) override;
    ChannelPtr getWhispersChannel() const override;
    ChannelPtr getMentionsChannel() const override;
    ChannelPtr getLiveChannel() const override;
    ChannelPtr getAutomodChannel() const override;

    QString getLastUserThatWhisperedMe() const override;
    void setLastUserThatWhisperedMe(const QString &user) override;

    void initEventAPIs(BttvLiveUpdates *bttvLiveUpdates,
                       SeventvEventAPI *seventvEventAPI) override;

    static void initializeConnection(IrcConnection *connection,
                                     ConnectionType type);

protected:
    std::shared_ptr<Channel> createChannel(const QString &channelName,
                                           bool anonymous = false);

    void privateMessageReceived(Communi::IrcPrivateMessage *message);
    void readConnectionMessageReceived(Communi::IrcMessage *message);
    void writeConnectionMessageReceived(Communi::IrcMessage *message);

    void onAnonymousReadConnected(IrcConnection *connection);
    void onAnonymousDisconnected();
    void markAnonymousChannelsConnected();
    void ensureAnonymousReadConnection();

    std::shared_ptr<Channel> getCustomChannel(const QString &channelname);

private:
    void onMessageSendRequested(const std::shared_ptr<TwitchChannel> &channel,
                                const QString &message, bool &sent);
    void onReplySendRequested(const std::shared_ptr<TwitchChannel> &channel,
                              const QString &message, const QString &replyId,
                              bool &sent);

    bool prepareToSend(const std::shared_ptr<TwitchChannel> &channel);

    // Rainbow message helpers. An empty `replyId` means "not a reply".
    void dispatchMessage(const std::shared_ptr<TwitchChannel> &channel,
                         const QString &message, const QString &replyId);
    std::optional<QString> colorForChannel(const QString &channelName);
    void sendWithColor(const std::shared_ptr<TwitchChannel> &channel,
                       const QString &message, const QString &replyId,
                       const QString &color, bool sendFirst);

    void refreshModeratedChannels();
    void applyModeratedChannelInfo();

    QMap<QString, std::weak_ptr<Channel>> channels;
    QMap<QString, std::weak_ptr<Channel>> anonymousChannels;
    std::mutex channelMutex;

    QObjectPtr<IrcConnection> writeConnection_ = nullptr;
    QObjectPtr<TwitchReadConnectionPool> readConnection_ = nullptr;
    QObjectPtr<IrcConnection> anonymousReadConnection_ = nullptr;
    bool anonymousReadConnectionStarted_ = false;

    QObjectPtr<RatelimitBucket> anonymousJoinBucket_;

    std::mutex connectionMutex_;

    pajlada::Signals::SignalHolder signalHolder;

    std::mutex lastMessageMutex_;
    std::queue<std::chrono::steady_clock::time_point> lastMessagePleb_;
    std::queue<std::chrono::steady_clock::time_point> lastMessageMod_;
    std::chrono::steady_clock::time_point lastErrorTimeSpeed_;
    std::chrono::steady_clock::time_point lastErrorTimeAmount_;

    // used for rainbow color usernames
    std::map<QString, int> rainbowHue;
    std::map<QString, int> nonPrimeColorsIndex;
    ChatColorCycler chatColorCycler_;

    QSet</* login */ QString> moderatedChannels;
    ScopedCancellationToken moderatedChannelFetchToken;
};

}  // namespace chatterino