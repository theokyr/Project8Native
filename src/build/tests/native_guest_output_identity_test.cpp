#include <rex/ui/presenter.h>

#if defined(REX_GUEST_OUTPUT_IDENTITY_VERSION) && REX_GUEST_OUTPUT_IDENTITY_VERSION >= 1 && \
    defined(REX_GUEST_OUTPUT_OBSERVER_VERSION) && REX_GUEST_OUTPUT_OBSERVER_VERSION >= 1

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <mutex>
#include <thread>

#if REX_PLATFORM_LINUX
#include <cerrno>
#include <pthread.h>
#endif

namespace {
using rex::ui::GuestOutputIdentity;
using rex::ui::Presenter;
using rex::ui::RawImage;

[[noreturn]] void fail(const char* message) {
    std::cerr << "Guest output identity: " << message << std::endl;
    // A failed synchronization assertion must not hang while joining a blocked
    // consumer. This executable owns all threads and no external resources.
    std::_Exit(1);
}
void require(bool condition, const char* message) {
    if (!condition) fail(message);
}

class Event {
public:
    void signal() {
        { std::lock_guard lock(mutex_); ready_ = true; }
        changed_.notify_all();
    }
    void wait() {
        std::unique_lock lock(mutex_);
        if (!changed_.wait_for(lock, std::chrono::seconds(5), [&] { return ready_; }))
            fail("barrier timed out");
    }
    bool ready() {
        std::lock_guard lock(mutex_);
        return ready_;
    }
private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool ready_ = false;
};

// Even a broken SDK lock which prevents a worker from reaching its next event
// produces a bounded failure, rather than making a CTest timeout look like a pass.
class Deadline {
public:
    Deadline() : thread_([this] {
        std::unique_lock lock(mutex_);
        if (!changed_.wait_for(lock, std::chrono::seconds(20), [&] { return done_; }))
            fail("overall deadline expired");
    }) {}
    ~Deadline() {
        { std::lock_guard lock(mutex_); done_ = true; }
        changed_.notify_all();
        thread_.join();
    }
private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool done_ = false;
    std::thread thread_;
};

class CpuPresenter final : public Presenter {
public:
    using Properties = GuestOutputProperties;
    using Enqueuer = std::function<bool(uint32_t, const Properties&)>;
    struct Snapshot {
        uint32_t slot = UINT32_MAX;
        Properties properties;
        uint32_t pixel = 0;
    };

    CpuPresenter() : Presenter({}) {
        require(InitializeCommonSurfaceIndependent(), "common initialization");
    }
    rex::ui::Surface::TypeFlags GetSupportedSurfaceTypes() const override { return 0; }
    bool CaptureGuestOutput(RawImage& image) override { image = {}; return false; }

    bool publish(uint64_t serial, uint32_t pixel, bool succeeds = true,
                 uint32_t width = 4, uint32_t height = 3) {
        return RefreshGuestOutputWithIdentity(serial, width, height, 4, 3,
            [=](GuestOutputRefreshContext& context) {
                auto& target = static_cast<Context&>(context);
                target.pixel.store(pixel);
                context.SetIs8bpc(true);
                return succeeds;
            });
    }
    bool publish_legacy(uint32_t pixel) {
        return RefreshGuestOutput(4, 3, 4, 3, [=](GuestOutputRefreshContext& context) {
            static_cast<Context&>(context).pixel.store(pixel);
            return true;
        });
    }
    bool blank() {
        return RefreshGuestOutputWithIdentity(999, 0, 0, 4, 3,
            [](GuestOutputRefreshContext&) -> bool { fail("inactive refresh called backend"); });
    }
    Snapshot consume() {
        Snapshot snapshot;
        auto lease = ConsumeGuestOutput(snapshot.slot, &snapshot.properties, nullptr);
        if (snapshot.slot != UINT32_MAX) snapshot.pixel = pixels_[snapshot.slot].load();
        return snapshot;
    }
    std::mutex* consumer_mutex() {
        uint32_t slot;
        auto lease = ConsumeGuestOutput(slot, nullptr, nullptr);
        return lease.mutex();
    }
    bool enqueue(const Enqueuer& callback) { return EnqueueGuestOutputCapture(callback); }

    // Deliberately reproduce the old lifetime error. This control still uses
    // the real mailbox selection; only its consumer lease ends too early.
    bool enqueue_early_release(const Enqueuer& callback) {
        uint32_t slot;
        Properties properties;
        auto lease = ConsumeGuestOutput(slot, &properties, nullptr);
        if (slot == UINT32_MAX) return false;
        lease.unlock();
        return callback(slot, properties);
    }
    uint32_t pixel(uint32_t slot) const { return pixels_.at(slot).load(); }

private:
    class Context final : public GuestOutputRefreshContext {
    public:
        Context(bool& is_8bpc, std::atomic<uint32_t>& target)
            : GuestOutputRefreshContext(is_8bpc), pixel(target) {}
        std::atomic<uint32_t>& pixel;
    };
    bool RefreshGuestOutputImpl(uint32_t slot, uint32_t, uint32_t,
        std::function<bool(GuestOutputRefreshContext&)> refresher, bool& is_8bpc) override {
        Context context(is_8bpc, pixels_.at(slot));
        return refresher(context);
    }
    SurfacePaintConnectResult ConnectOrReconnectPaintingToSurfaceFromUIThread(
        rex::ui::Surface&, uint32_t, uint32_t, bool, bool&) override {
        fail("CPU fixture connected a surface");
    }
    void DisconnectPaintingFromSurfaceFromUIThreadImpl() override {
        fail("CPU fixture disconnected a surface");
    }
    PaintResult PaintAndPresentImpl(bool) override { fail("CPU fixture painted"); }
    // Atomic storage makes the intentional negative control an observable
    // overwrite, never a C++ data race or a simulated mailbox implementation.
    std::array<std::atomic<uint32_t>, 3> pixels_{};
};

void publication() {
    CpuPresenter presenter;
    unsigned callbacks = 0;
    require(!presenter.enqueue([&](uint32_t, const auto&) { ++callbacks; return true; }),
            "initial mailbox must be inactive");
    require(callbacks == 0, "inactive capture invoked callback");
    require(presenter.publish(71, 0x11223344), "first publication");
    const auto first = presenter.consume();
    require(first.slot < 3 && first.pixel == 0x11223344 &&
            first.properties.output_swap_serial == 71 && first.properties.refresh_generation > 0 &&
            first.properties.frontbuffer_width == 4 && first.properties.frontbuffer_height == 3,
            "first published properties/pixels");

    require(!presenter.publish(72, 0x55667788, false, 7, 2), "failed refresh succeeded");
    const auto failed = presenter.consume();
    require(failed.slot == first.slot && failed.pixel == first.pixel &&
            failed.properties.output_swap_serial == first.properties.output_swap_serial &&
            failed.properties.refresh_generation == first.properties.refresh_generation &&
            failed.properties.frontbuffer_width == 4 && failed.properties.frontbuffer_height == 3,
            "failed refresh changed published identity");
    require(presenter.publish(73, 0x99aabbcc, true, 7, 2), "second publication");
    const auto second = presenter.consume();
    require(second.pixel == 0x99aabbcc && second.properties.output_swap_serial == 73 &&
            second.properties.refresh_generation > first.properties.refresh_generation &&
            second.properties.frontbuffer_width == 7 && second.properties.frontbuffer_height == 2,
            "successful refresh did not advance complete identity");
    require(presenter.publish(74, second.pixel, true, 7, 2), "same-pixel publication");
    const auto repeated_pixels = presenter.consume();
    require(repeated_pixels.pixel == second.pixel &&
            repeated_pixels.properties.output_swap_serial == 74 &&
            repeated_pixels.properties.refresh_generation > second.properties.refresh_generation &&
            repeated_pixels.properties.frontbuffer_width == 7 &&
            repeated_pixels.properties.frontbuffer_height == 2,
            "same pixels did not receive a new publication identity");
    require(!presenter.enqueue([&](uint32_t, const auto&) { ++callbacks; return false; }),
            "enqueue did not propagate callback failure");
    require(callbacks == 1, "active failed enqueue callback count");

    require(!presenter.blank(), "blank refresh reported an image");
    const auto blank = presenter.consume();
    require(blank.slot == UINT32_MAX && !blank.properties.IsActive() &&
            blank.properties.output_swap_serial == 0, "blank refresh left active identity");
    require(!presenter.enqueue([&](uint32_t, const auto&) { ++callbacks; return true; }),
            "blank capture succeeded");
    require(callbacks == 1, "blank capture invoked callback");
    require(!presenter.blank(), "repeated blank refresh reported an image");

    require(presenter.publish_legacy(0xa1b2c3d4), "legacy refresh failed");
    const auto legacy = presenter.consume();
    require(legacy.pixel == 0xa1b2c3d4 && legacy.properties.output_swap_serial == 0 &&
            legacy.properties.refresh_generation > repeated_pixels.properties.refresh_generation,
            "legacy refresh invented or retained swap identity");
    require(presenter.enqueue([&](uint32_t slot, const auto& properties) {
                ++callbacks;
                return properties.output_swap_serial == 0 &&
                       presenter.pixel(slot) == 0xa1b2c3d4;
            }) && callbacks == 2, "legacy zero-identity mailbox lease failed");

    RawImage image; image.width = image.height = 1; image.stride = 4; image.data = {1, 2, 3, 4};
    GuestOutputIdentity identity{99, 100, 11, 12};
    require(!presenter.CaptureGuestOutputWithIdentity(image, identity),
            "unimplemented identity capture succeeded");
    require(image.width == 0 && image.height == 0 && image.stride == 0 && image.data.empty() &&
            identity.swap_serial == 0 && identity.refresh_generation == 0 &&
            identity.source_width == 0 && identity.source_height == 0,
            "unimplemented identity capture failed to clear outputs");
}

void published_observer() {
    CpuPresenter presenter;
    unsigned callbacks = 0;
    uint64_t expected_serial = 201, previous_generation = 0;
    uint32_t expected_pixel = 0x10203040, expected_width = 4, expected_height = 3;
    presenter.SetGuestOutputPublishedCallback([&](const GuestOutputIdentity& identity) {
        ++callbacks;
        require(identity.swap_serial == expected_serial &&
                identity.refresh_generation > previous_generation &&
                identity.source_width == expected_width && identity.source_height == expected_height,
                "observer received stale or incomplete publication metadata");
        // Acquire the real mailbox from inside the publication observer. This
        // would deadlock if the publisher retained its consumer lock, and it
        // would expose the preceding image if called inside the refresher.
        require(presenter.enqueue([&](uint32_t slot, const auto& properties) {
                    return properties.output_swap_serial == identity.swap_serial &&
                           properties.refresh_generation == identity.refresh_generation &&
                           properties.frontbuffer_width == identity.source_width &&
                           properties.frontbuffer_height == identity.source_height &&
                           presenter.pixel(slot) == expected_pixel;
                }), "observer cannot acquire its exact freshly published image");
        previous_generation = identity.refresh_generation;
    });
    require(!presenter.blank() && callbacks == 0, "initial inactive refresh invoked observer");
    require(presenter.publish(expected_serial, expected_pixel) && callbacks == 1,
            "active publication observer not synchronous");
    require(!presenter.publish(202, 0x55667788, false, 7, 2) && callbacks == 1,
            "failed publication invoked observer");
    require(!presenter.blank() && callbacks == 1, "inactive publication invoked observer");
    require(!presenter.blank() && callbacks == 1, "repeated inactive publication invoked observer");
    require(presenter.publish_legacy(0x99887766) && callbacks == 1,
            "legacy publication invented an observer identity");
    require(presenter.publish(0, 0xaabbccdd) && callbacks == 1,
            "unknown-serial publication invoked observer");
    expected_serial = 203; expected_pixel = 0x1234abcd; expected_width = 7; expected_height = 2;
    require(presenter.publish(expected_serial, expected_pixel, true, expected_width, expected_height) &&
            callbacks == 2, "changed dimensions not observed after publication");
    presenter.SetGuestOutputPublishedCallback({});
    require(presenter.publish(204, 0x88776655) && callbacks == 2,
            "cleared observer received a later publication");
}

void observer_removal() {
    CpuPresenter presenter;
    Event entered, release_callback, clear_attempting, clear_done;
    std::atomic<bool> callback_active = false;
    std::atomic<unsigned> callbacks = 0;
    presenter.SetGuestOutputPublishedCallback([&](const GuestOutputIdentity& identity) {
        require(identity.swap_serial == 301, "removal fixture received wrong publication");
        ++callbacks;
        callback_active.store(true);
        entered.signal();
        release_callback.wait();
        require(!clear_done.ready(), "observer clear completed while its callback was held");
        callback_active.store(false);
    });
    std::thread producer([&] {
        require(presenter.publish(301, 0x33445566), "removal fixture publication failed");
    });
    entered.wait();
    std::thread clearer([&] {
        clear_attempting.signal();
        presenter.SetGuestOutputPublishedCallback({});
        require(!callback_active.load(), "observer clear returned before callback exit");
        clear_done.signal();
    });
    clear_attempting.wait();
    // This tests removal concurrent with a held callback and the observed
    // return order. The event precedes the setter call: unlike the consumer
    // lease test, this is not a direct probe of the private observer mutex.
    require(!clear_done.ready(), "clear raced past a held observer callback");
    release_callback.signal();
    producer.join();
    clear_done.wait();
    clearer.join();
    require(callbacks.load() == 1, "unexpected callback count during removal");
    for (uint64_t serial = 302; serial <= 305; ++serial)
        require(presenter.publish(serial, uint32_t(serial)), "post-removal publication failed");
    require(callbacks.load() == 1, "observer called after removal completed");
}

void interleaving(bool early_release) {
    CpuPresenter presenter;
    constexpr uint32_t a = 0x1122eeff;
    require(presenter.publish(101, a), "publish A");
    // Obtain the real consumer mutex via a normal lease, without changing SDK
    // visibility or depending on the scheduler reaching a competing lock call.
    [[maybe_unused]] auto* consumer_mutex = presenter.consumer_mutex();
    Event selected, copy_allowed, competitor_attempting, competitor_done;
    RawImage private_image;
    GuestOutputIdentity private_identity;
    uint32_t selected_slot = UINT32_MAX;
    bool capture_succeeded = false;
    CpuPresenter::Snapshot competing;
    std::thread capture([&] {
        const auto callback = [&](uint32_t slot, const CpuPresenter::Properties& properties) {
            selected_slot = slot;
            private_identity = {properties.output_swap_serial, properties.refresh_generation,
                                properties.frontbuffer_width, properties.frontbuffer_height};
            selected.signal();
            copy_allowed.wait();
            // Model queue submission copying to a request-private buffer. The
            // source must still be protected at this point; waiting/reading the
            // private buffer after the callback does not require the mailbox.
            private_image.width = private_identity.source_width;
            private_image.height = private_identity.source_height;
            private_image.stride = private_image.width * 4;
            private_image.data.resize(private_image.stride * private_image.height);
            const auto pixel = presenter.pixel(slot);
            for (size_t offset = 0; offset < private_image.data.size(); offset += sizeof(pixel))
                std::memcpy(private_image.data.data() + offset, &pixel, sizeof(pixel));
            return true;
        };
        capture_succeeded = early_release ? presenter.enqueue_early_release(callback)
                                         : presenter.enqueue(callback);
    });
    selected.wait();
    require(selected_slot < 3 && presenter.pixel(selected_slot) == a, "selected A");
#if REX_PLATFORM_LINUX
    // The callback is paused in the capture thread and no competitor exists
    // yet. EBUSY therefore identifies this callback's actual consumer lease.
    // The deliberately early-released path must make the same mutex available.
    const int lock_result = pthread_mutex_trylock(consumer_mutex->native_handle());
    if (early_release) {
        require(lock_result == 0, "negative control retained the consumer mutex");
        require(pthread_mutex_unlock(consumer_mutex->native_handle()) == 0,
                "negative control mutex probe unlock");
    } else {
        require(lock_result == EBUSY, "capture callback does not hold the consumer mutex");
    }
#endif
    require(presenter.publish(102, 0x22334455, true, 7, 2), "publish B");
    std::thread consumer([&] {
        competitor_attempting.signal();
        competing = presenter.consume();
        competitor_done.signal();
    });
    competitor_attempting.wait();
    // In the negative control, force the competitor to advance to B before
    // recycling. In production it cannot advance until A's callback ends.
    // No sleep or successful timeout is used to construct either schedule.
    if (early_release) competitor_done.wait();
    for (uint32_t serial = 103; serial <= 111; ++serial) {
        require(presenter.publish(serial, 0x33000000 | serial), "publish C..K");
        if (!early_release) {
            require(presenter.pixel(selected_slot) == a, "A overwritten before enqueue");
            require(!competitor_done.ready(), "consumer advanced while A was leased");
        }
    }
    if (early_release)
        require(presenter.pixel(selected_slot) != a, "negative control did not recycle A");
    copy_allowed.signal();
    capture.join();
    competitor_done.wait();
    consumer.join();
    require(capture_succeeded, "capture callback failed");
    require(competing.slot != selected_slot && competing.properties.output_swap_serial >= 102,
            "competing consumer never advanced");
    // Once the enqueue callback has returned, ordinary production must be
    // able to reuse A too. The request-private result must remain unchanged.
    bool recycled = presenter.pixel(selected_slot) != a;
    for (uint32_t serial = 112; serial <= 120; ++serial) {
        require(presenter.publish(serial, 0x44000000 | serial), "publication after release");
        recycled |= presenter.pixel(selected_slot) != a;
    }
    require(recycled, "mailbox A was never reusable after release");
    require(private_identity.swap_serial == 101 && private_identity.refresh_generation > 0 &&
            private_identity.source_width == 4 && private_identity.source_height == 3 &&
            private_image.width == 4 && private_image.height == 3 && private_image.stride == 16 &&
            private_image.data.size() == 48, "captured metadata changed from A");
    for (size_t offset = 0; offset < private_image.data.size(); offset += sizeof(a)) {
        uint32_t pixel;
        std::memcpy(&pixel, private_image.data.data() + offset, sizeof(pixel));
        require(early_release ? pixel != a : pixel == a,
                "capture lifetime positive/negative control was not discriminating");
    }
}
}  // namespace

int main() {
    Deadline deadline;
    publication();
    published_observer();
    observer_removal();
    interleaving(false);
    interleaving(true);
    std::cout << "guest output identity: publication, failed refresh, blank, legacy, "
                 "unsupported API, post-publication observer/removal, held mailbox and "
                 "early-release negative control passed\n";
    return 0;
}

#else

int main() { return 77; }

#endif
