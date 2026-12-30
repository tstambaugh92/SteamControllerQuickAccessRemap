// SPDX-License-Identifier: GPL-2.0-only
// Tray icon, key listener and virtual keyboard. Runs unprivileged; the helper
// process does the part that needs capabilities.
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QIcon>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLockFile>
#include <QMenu>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QVBoxLayout>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <functional>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {

constexpr int kXkbOffset = 8;  // Wayland/X key codes are evdev codes + 8
constexpr int kMaxKey = 247;   // highest evdev code that fits in an xkb key code

class VirtualKeyboard {
public:
    VirtualKeyboard()
    {
        fd_ = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd_ < 0) {
            fail();
            return;
        }
        // Register every key up front so that remapping needs no new device.
        bool ok = ioctl(fd_, UI_SET_EVBIT, EV_KEY) == 0;
        for (int key = 1; ok && key <= kMaxKey; ++key)
            ok = ioctl(fd_, UI_SET_KEYBIT, key) == 0;

        uinput_setup setup{};
        setup.id.bustype = BUS_VIRTUAL;
        std::strncpy(setup.name, "Quick Access Remap keyboard", UINPUT_MAX_NAME_SIZE - 1);
        ok = ok && ioctl(fd_, UI_DEV_SETUP, &setup) == 0 && ioctl(fd_, UI_DEV_CREATE) == 0;
        if (!ok) {
            fail();
            close(fd_);
            fd_ = -1;
        }
    }

    ~VirtualKeyboard()
    {
        if (fd_ < 0)
            return;
        release();
        ioctl(fd_, UI_DEV_DESTROY);
        close(fd_);
    }

    VirtualKeyboard(const VirtualKeyboard &) = delete;
    VirtualKeyboard &operator=(const VirtualKeyboard &) = delete;

    void press(int key)
    {
        release();
        held_ = key;
        send(key, 1);
    }

    // Releases whatever was pressed, even if the mapping has changed since.
    void release()
    {
        if (held_)
            send(held_, 0);
        held_ = 0;
    }

    QString error() const { return error_; }

private:
    void fail() { error_ = QStringLiteral("Cannot use /dev/uinput: %1").arg(QString::fromLocal8Bit(std::strerror(errno))); }

    void send(int key, int value)
    {
        if (fd_ < 0)
            return;
        input_event events[2]{};
        events[0].type = EV_KEY;
        events[0].code = static_cast<__u16>(key);
        events[0].value = value;
        events[1].type = EV_SYN;
        events[1].code = SYN_REPORT;
        if (write(fd_, events, sizeof(events)) != static_cast<ssize_t>(sizeof(events)))
            qWarning("uinput write failed: %s", std::strerror(errno));
    }

    int fd_ = -1;
    int held_ = 0;
    QString error_;
};

// Small window opened from the tray. Doubles as the key listener.
class Panel : public QWidget {
public:
    std::function<void(int code, const QString &name)> onKeyChosen;

    Panel()
    {
        setWindowTitle(QStringLiteral("Quick Access Remap"));
        setMinimumWidth(320);
        auto *layout = new QVBoxLayout(this);
        for (QLabel *label : {&status_, &key_}) {
            label->setAlignment(Qt::AlignCenter);
            label->setWordWrap(true);
            layout->addWidget(label);
        }
        QFont font = key_.font();
        font.setPointSizeF(font.pointSizeF() * 1.4);
        key_.setFont(font);

        // Without focus, buttons cannot swallow Space, Enter or Tab.
        for (QPushButton *button : {&change_, &print_, &quit_}) {
            button->setFocusPolicy(Qt::NoFocus);
            layout->addWidget(button);
        }
        print_.setText(QStringLiteral("Use Print Screen"));
        quit_.setText(QStringLiteral("Quit"));
        connect(&change_, &QPushButton::clicked, this, [this] { setListening(!listening_); });
        // KWin takes this key for Spectacle before any window can see it.
        connect(&print_, &QPushButton::clicked, this, [this] { choose(KEY_SYSRQ, QStringLiteral("Print Screen")); });
        connect(&quit_, &QPushButton::clicked, qApp, &QCoreApplication::quit);
        setListening(false);
    }

    bool listening() const { return listening_; }

    void setStatus(const QString &text) { status_.setText(text); }

    void setKeyName(const QString &name)
    {
        keyName_ = name;
        setListening(listening_);
    }

    void open(bool listen)
    {
        setListening(listen);
        show();
        raise();
        activateWindow();
    }

protected:
    // event() rather than keyPressEvent(), so Tab arrives here too.
    bool event(QEvent *event) override
    {
        if (listening_ && event->type() == QEvent::ShortcutOverride) {
            event->accept();
            return true;
        }
        if (listening_ && event->type() == QEvent::KeyPress) {
            auto *press = static_cast<QKeyEvent *>(event);
            const int code = static_cast<int>(press->nativeScanCode()) - kXkbOffset;
            if (!press->isAutoRepeat() && code >= 1 && code <= kMaxKey) {
                QString name = QKeySequence(press->key()).toString(QKeySequence::NativeText);
                bool printable = !name.isEmpty();
                for (QChar c : std::as_const(name))
                    printable = printable && c.isPrint();
                if (!printable || press->key() == Qt::Key_unknown)
                    name = QStringLiteral("Key %1").arg(code);
                choose(code, name);
            }
            return true;
        }
        return QWidget::event(event);
    }

    void closeEvent(QCloseEvent *event) override
    {
        setListening(false);
        QWidget::closeEvent(event);
    }

private:
    void choose(int code, const QString &name)
    {
        listening_ = false;
        onKeyChosen(code, name);
    }

    void setListening(bool listening)
    {
        listening_ = listening;
        key_.setText(listening ? QStringLiteral("Press any key...")
                               : QStringLiteral("Quick Access → %1").arg(keyName_));
        change_.setText(listening ? QStringLiteral("Cancel") : QStringLiteral("Change key"));
        print_.setVisible(listening);
        setFocus();
    }

    QLabel status_, key_;
    QPushButton change_, print_, quit_;
    QString keyName_;
    bool listening_ = false;
};

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("quick-access-remap"));
    app.setApplicationDisplayName(QStringLiteral("Quick Access Remap"));
    app.setDesktopFileName(QStringLiteral("quick-access-remap"));
    app.setQuitOnLastWindowClosed(false);

    QLockFile lock(QDir(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation))
                       .filePath(QStringLiteral("quick-access-remap.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock()) {
        qWarning("quick-access-remap is already running");
        return 1;
    }

    QSettings settings(QStringLiteral("quick-access-remap"), QStringLiteral("quick-access-remap"));
    int keyCode = settings.value(QStringLiteral("key/code"), KEY_F12).toInt();
    QString keyName = settings.value(QStringLiteral("key/name"), QStringLiteral("F12")).toString();
    if (keyCode < 1 || keyCode > kMaxKey) {
        keyCode = KEY_F12;
        keyName = QStringLiteral("F12");
    }

    VirtualKeyboard keyboard;
    Panel panel;
    QMenu menu;
    QSystemTrayIcon tray(QIcon::fromTheme(QStringLiteral("input-gamepad")));

    const QString uinputError = keyboard.error();
    const auto setStatus = [&](const QString &text) {
        const QString shown = uinputError.isEmpty() ? text : uinputError;
        panel.setStatus(shown);
        tray.setToolTip(QStringLiteral("Quick Access → %1\n%2").arg(keyName, shown));
    };
    QString status = QStringLiteral("Starting...");

    QAction *changeAction = menu.addAction(QString());
    const auto showKey = [&] {
        changeAction->setText(QStringLiteral("Change key (%1)...").arg(keyName));
        panel.setKeyName(keyName);
        setStatus(status);
    };
    QObject::connect(changeAction, &QAction::triggered, &panel, [&] { panel.open(true); });
    menu.addSeparator();
    QObject::connect(menu.addAction(QIcon::fromTheme(QStringLiteral("application-exit")), QStringLiteral("Quit")),
                     &QAction::triggered, &app, &QCoreApplication::quit);

    panel.onKeyChosen = [&](int code, const QString &name) {
        keyboard.release();
        keyCode = code;
        keyName = name;
        settings.setValue(QStringLiteral("key/code"), code);
        settings.setValue(QStringLiteral("key/name"), name);
        showKey();
    };

    tray.setContextMenu(&menu);
    QObject::connect(&tray, &QSystemTrayIcon::activated, &panel, [&](QSystemTrayIcon::ActivationReason reason) {
        if (reason != QSystemTrayIcon::Trigger)
            return;
        if (panel.isVisible())
            panel.close();
        else
            panel.open(false);
    });

    QProcess helper;
    helper.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    QObject::connect(&helper, &QProcess::readyReadStandardOutput, &app, [&] {
        while (helper.canReadLine()) {
            const QString line = QString::fromLocal8Bit(helper.readLine()).trimmed();
            if (line == QLatin1String("down")) {
                // While listening, the controller must not pick its own key.
                if (!panel.listening())
                    keyboard.press(keyCode);
            } else if (line == QLatin1String("up")) {
                keyboard.release();
            } else if (line.startsWith(QLatin1String("devices "))) {
                // A puck counts as several interfaces, so do not show a number.
                // An attach error is more useful than "none found".
                if (line != QLatin1String("devices 0"))
                    status = QStringLiteral("Active");
                else if (!status.startsWith(QLatin1String("Error")))
                    status = QStringLiteral("No Steam Controller found");
                setStatus(status);
            } else if (line.startsWith(QLatin1String("error "))) {
                status = QStringLiteral("Error: %1").arg(line.mid(6));
                setStatus(status);
            }
        }
    });
    const auto helperGone = [&](const QString &reason) {
        keyboard.release();
        if (!status.startsWith(QLatin1String("Error")))
            status = QStringLiteral("Error: %1").arg(reason);
        setStatus(status);
        tray.showMessage(QStringLiteral("Quick Access remap is off"), status, QSystemTrayIcon::Warning);
    };
    QObject::connect(&helper, &QProcess::finished, &app, [&] { helperGone(QStringLiteral("helper stopped")); });
    QObject::connect(&helper, &QProcess::errorOccurred, &app, [&](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            helperGone(QStringLiteral("cannot start helper: %1").arg(helper.errorString()));
    });

    showKey();
    tray.show();
    helper.start(QDir(app.applicationDirPath()).filePath(QStringLiteral("quick-access-remap-helper")), QStringList());

    const int result = app.exec();

    // Closing stdin asks the helper to exit, which detaches the filters.
    helper.disconnect();
    helper.closeWriteChannel();
    if (helper.state() != QProcess::NotRunning && !helper.waitForFinished(2000)) {
        helper.kill();
        helper.waitForFinished(1000);
    }
    return result;
}
