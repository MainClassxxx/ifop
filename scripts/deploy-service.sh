#!/bin/bash
# 一键部署 ifop_module 到板端目录，并注册开机自启（systemd 或 BusyBox/SysV）。
#
# 用法（在 RV1126B 板端执行，需 root）:
#   sudo ./scripts/deploy-service.sh [构建输出目录]
#   sudo ./scripts/deploy-service.sh --source build/rv1126b_all-Debug
#   sudo ./scripts/deploy-service.sh --uninstall
#
# 构建输出目录须含: ifop_module、param/、model/、od_pp/、web/

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

SERVICE_NAME="ifop_module"
DEFAULT_INSTALL_DIR="/opt/ifop_module"
DEFAULT_CAN_IFACE="can0"

INSTALL_DIR="$DEFAULT_INSTALL_DIR"
SOURCE_DIR=""
CAN_IFACE="$DEFAULT_CAN_IFACE"
QT_PREFIX=""
SKIP_CAN_INIT=0
NO_START=0
UNINSTALL=0
REPAIR=0

QT_LIB_DIR=""
QT_PLUGIN_DIR=""

usage() {
    cat <<'EOF'
ifop_module 一键部署 & 开机自启（systemd / BusyBox SysV）

用法:
  sudo deploy-service.sh [选项] [构建输出目录]

选项:
  --source DIR         构建输出目录（含 ifop_module 与 param/model/od_pp/web）
  --install-dir DIR    安装目录（默认 /opt/ifop_module）
  --can-iface IFACE    CAN 接口名（默认 can0）
  --qt-prefix DIR      Qt 安装前缀（自动探测失败时手动指定）
  --skip-can-init      不在服务启动前执行 can-init.sh
  --no-start           仅安装，不立即启动服务
  --repair             仅重建启动脚本与服务单元（不复制程序）
  --uninstall          停止并卸载服务与安装目录
  -h, --help           显示本帮助

示例:
  # 从默认构建目录部署
  sudo ./scripts/deploy-service.sh build/rv1126b_all-Debug

  # 指定源目录与 Qt 前缀
  sudo ./scripts/deploy-service.sh --source /home/linaro/deploy/bin \
      --qt-prefix /opt/rv1126b_debian11_qt5.15.8/target

  # 卸载
  sudo ./scripts/deploy-service.sh --uninstall
EOF
}

log() { echo "[deploy] $*"; }
die() { echo "[deploy] 错误: $*" >&2; exit 1; }

require_root() {
    if [ "$(id -u)" -ne 0 ]; then
        die "请使用 root 执行: sudo $0 $*"
    fi
}

# Buildroot 常无 systemd（BusyBox init）；Debian 板端有 systemd。
detect_init_backend() {
    if command -v systemctl >/dev/null 2>&1; then
        if [ -d /run/systemd/system ] || [ -d /etc/systemd ] || [ -d /lib/systemd/system ]; then
            echo systemd
            return
        fi
        # systemctl 存在但目录未建：仍按 systemd 处理，写入时 mkdir -p
        if systemctl --version >/dev/null 2>&1; then
            echo systemd
            return
        fi
    fi
    if [ -d /etc/init.d ]; then
        echo sysv
        return
    fi
    echo none
}

parse_args() {
    while [ $# -gt 0 ]; do
        case "$1" in
            --source)
                SOURCE_DIR="${2:-}"
                shift 2
                ;;
            --install-dir)
                INSTALL_DIR="${2:-}"
                shift 2
                ;;
            --can-iface)
                CAN_IFACE="${2:-}"
                shift 2
                ;;
            --qt-prefix)
                QT_PREFIX="${2:-}"
                shift 2
                ;;
            --skip-can-init)
                SKIP_CAN_INIT=1
                shift
                ;;
            --no-start)
                NO_START=1
                shift
                ;;
            --repair)
                REPAIR=1
                shift
                ;;
            --uninstall)
                UNINSTALL=1
                shift
                ;;
            -h|--help)
                usage
                exit 0
                ;;
            --)
                shift
                break
                ;;
            -*)
                die "未知选项: $1（使用 --help 查看帮助）"
                ;;
            *)
                if [ -z "$SOURCE_DIR" ]; then
                    SOURCE_DIR="$1"
                else
                    die "多余的参数: $1"
                fi
                shift
                ;;
        esac
    done
}

qt_lib_has_websockets() {
    local libdir="$1"
    [ -f "$libdir/libQt5WebSockets.so.5" ] || \
        [ -f "$libdir/libQt5WebSockets.so" ] || \
        ls "$libdir"/libQt5WebSockets.so.5.* >/dev/null 2>&1
}

plugin_dir_for_prefix() {
    local prefix="$1"
    if [ -d "$prefix/plugins" ]; then
        echo "$prefix/plugins"
    elif [ -d "$prefix/lib/plugins" ]; then
        echo "$prefix/lib/plugins"
    elif [ -d "/usr/lib/aarch64-linux-gnu/qt5/plugins" ]; then
        echo "/usr/lib/aarch64-linux-gnu/qt5/plugins"
    fi
}

apply_qt_paths() {
    local libdir="$1"
    local prefix="${2:-}"

    QT_LIB_DIR="$libdir"
    if [ -n "$prefix" ]; then
        QT_PLUGIN_DIR="$(plugin_dir_for_prefix "$prefix")"
    elif [ "$(basename "$libdir")" = "lib" ]; then
        QT_PLUGIN_DIR="$(plugin_dir_for_prefix "$(dirname "$libdir")")"
    else
        QT_PLUGIN_DIR="$(plugin_dir_for_prefix "/usr")"
    fi
}

detect_qt_paths() {
    QT_LIB_DIR=""
    QT_PLUGIN_DIR=""

    local bin="${1:-}"
    local candidate libdir prefix resolved

    if [ -n "$QT_PREFIX" ]; then
        if [ -d "$QT_PREFIX/lib" ] && qt_lib_has_websockets "$QT_PREFIX/lib"; then
            apply_qt_paths "$QT_PREFIX/lib" "$QT_PREFIX"
            return 0
        fi
        die "--qt-prefix 无效: $QT_PREFIX/lib 中未找到 libQt5WebSockets"
    fi

    # 1) 从已解析的 ldd 路径推断（板端手动运行成功时最准）
    if [ -n "$bin" ] && [ -x "$bin" ] && command -v ldd >/dev/null 2>&1; then
        resolved="$(ldd "$bin" 2>/dev/null | awk '/libQt5Core\.so/{print $3; exit}')"
        if [ -n "$resolved" ] && [ -f "$resolved" ]; then
            libdir="$(cd "$(dirname "$resolved")" && pwd)"
            if qt_lib_has_websockets "$libdir"; then
                apply_qt_paths "$libdir"
                return 0
            fi
        fi
    fi

    # 2) qmake 查询
    if command -v qmake >/dev/null 2>&1; then
        prefix="$(qmake -query QT_INSTALL_PREFIX 2>/dev/null || true)"
        if [ -n "$prefix" ] && [ -d "$prefix/lib" ] && qt_lib_has_websockets "$prefix/lib"; then
            apply_qt_paths "$prefix/lib" "$prefix"
            return 0
        fi
    fi

    # 3) 常见交叉编译 / 板端路径
    for candidate in \
        /opt/rv1126b_debian11_qt5.15.8/target/lib \
        /usr/lib/aarch64-linux-gnu \
        /home/sunrise/arm-qt5.15.2/lib \
        /home/linaro/qt5/lib; do
        if qt_lib_has_websockets "$candidate"; then
            if [ "$(basename "$candidate")" = "lib" ]; then
                apply_qt_paths "$candidate" "$(dirname "$candidate")"
            else
                apply_qt_paths "$candidate" "/usr"
            fi
            return 0
        fi
    done

    # 4) 全盘搜索（限深度，避免过慢）
    if command -v find >/dev/null 2>&1; then
        resolved="$(find /opt /usr/lib /home -maxdepth 6 -name 'libQt5WebSockets.so.5*' 2>/dev/null | head -1 || true)"
        if [ -n "$resolved" ]; then
            libdir="$(cd "$(dirname "$resolved")" && pwd)"
            apply_qt_paths "$libdir"
            return 0
        fi
    fi

    return 1
}

verify_binary_libs() {
    local bin="$1"
    local missing

    [ -x "$bin" ] || return 0
    command -v ldd >/dev/null 2>&1 || return 0

    missing="$(bash -c '
        set +u
        [ -f /etc/profile ] && source /etc/profile
        if [ -f /etc/environment ]; then set -a; source /etc/environment; set +a; fi
        '"${QT_LIB_DIR:+export LD_LIBRARY_PATH=\"$QT_LIB_DIR:/usr/lib/librk:\${LD_LIBRARY_PATH:-}\"}"'
        ldd "'"$bin"'" 2>/dev/null | grep "not found" || true
    ')"

    if [ -n "$missing" ]; then
        echo "$missing" >&2
        cat >&2 <<EOF
[deploy] 错误: 动态库未就绪（已尝试 source /etc/profile）。
  请确认 root 登录后 source /etc/profile 能正常 ldd/运行程序。
  或指定 Qt 路径: sudo $0 --repair --qt-prefix <Qt前缀>
EOF
        return 1
    fi
    return 0
}

detect_source_dir() {
    if [ -n "$SOURCE_DIR" ]; then
        SOURCE_DIR="$(cd "$SOURCE_DIR" 2>/dev/null && pwd || true)"
        [ -n "$SOURCE_DIR" ] || die "源目录不存在: $SOURCE_DIR"
        return 0
    fi

    local candidates=(
        "$REPO_ROOT/build/rv1126b_all-Debug"
        "$REPO_ROOT/build/rv1126b_qt5_15_8-Debug"
        "$REPO_ROOT/build/rv1126b_qt5_15_8-Debug/deploy/bin"
        "$REPO_ROOT/build/rv1126b_all-Debug/deploy/bin"
        "$PWD"
    )

    local dir
    for dir in "${candidates[@]}"; do
        if [ -x "$dir/ifop_module" ]; then
            SOURCE_DIR="$(cd "$dir" && pwd)"
            return 0
        fi
    done

    die "未找到构建输出目录。请指定: sudo $0 --source <build-dir>"
}

verify_source() {
    [ -x "$SOURCE_DIR/ifop_module" ] || die "源目录缺少可执行文件: $SOURCE_DIR/ifop_module"

    local missing=()
    for item in param model od_pp web; do
        [ -e "$SOURCE_DIR/$item" ] || missing+=("$item")
    done

    if [ "${#missing[@]}" -gt 0 ]; then
        log "警告: 源目录缺少 ${missing[*]}，部署后请确认运行资源完整"
    fi
}

backup_existing_config() {
    local cfg="$INSTALL_DIR/param/config.yaml"
    local geom="$INSTALL_DIR/param/count_geometry.yaml"
    BACKUP_CONFIG=""
    BACKUP_GEOM=""

    if [ -f "$cfg" ]; then
        BACKUP_CONFIG="$(mktemp)"
        cp -a "$cfg" "$BACKUP_CONFIG"
    fi
    if [ -f "$geom" ]; then
        BACKUP_GEOM="$(mktemp)"
        cp -a "$geom" "$BACKUP_GEOM"
    fi
}

restore_existing_config() {
    if [ -n "${BACKUP_CONFIG:-}" ] && [ -f "$BACKUP_CONFIG" ]; then
        cp -a "$BACKUP_CONFIG" "$INSTALL_DIR/param/config.yaml"
        rm -f "$BACKUP_CONFIG"
        log "已保留现有 param/config.yaml"
    fi
    if [ -n "${BACKUP_GEOM:-}" ] && [ -f "$BACKUP_GEOM" ]; then
        cp -a "$BACKUP_GEOM" "$INSTALL_DIR/param/count_geometry.yaml"
        rm -f "$BACKUP_GEOM"
        log "已保留现有 param/count_geometry.yaml"
    fi
}

install_files() {
    log "安装目录: $INSTALL_DIR"
    log "源目录:   $SOURCE_DIR"

    mkdir -p "$INSTALL_DIR"
    backup_existing_config

    install -m 0755 "$SOURCE_DIR/ifop_module" "$INSTALL_DIR/ifop_module"

    for item in param model od_pp web; do
        if [ -e "$SOURCE_DIR/$item" ]; then
            rm -rf "$INSTALL_DIR/$item"
            cp -a "$SOURCE_DIR/$item" "$INSTALL_DIR/"
        fi
    done

    if [ -f "$INSTALL_DIR/od_pp/od_pp" ]; then
        chmod +x "$INSTALL_DIR/od_pp/od_pp" || true
    fi

    mkdir -p "$INSTALL_DIR/data" "$INSTALL_DIR/scripts"
    install -m 0755 "$REPO_ROOT/scripts/can-init.sh" "$INSTALL_DIR/scripts/can-init.sh"

    restore_existing_config

    # 首次部署：若无 config.yaml，保留 example 供程序首次启动生成
    if [ ! -f "$INSTALL_DIR/param/config.yaml" ] && [ -f "$INSTALL_DIR/param/config.yaml.example" ]; then
        log "首次部署：param/config.yaml 将在程序启动时自动生成"
    fi
}

write_run_wrapper() {
    local wrapper="$INSTALL_DIR/ifop_module-run.sh"

    cat >"$wrapper" <<'EOF'
#!/bin/bash
# 由 deploy-service.sh 生成，请勿手工修改
# systemd 不加载 login shell 环境，需与手动运行一致: source /etc/profile
set -euo pipefail

if [ -f /etc/profile ]; then
    set +u
    # shellcheck disable=SC1091
    source /etc/profile
    set -u
fi
if [ -f /etc/environment ]; then
    set -a
    # shellcheck disable=SC1091
    source /etc/environment
    set +a
fi
EOF

    cat >>"$wrapper" <<EOF
cd "$INSTALL_DIR"

export QT_XCB_GL_INTEGRATION=none
export QT_QPA_PLATFORM="\${QT_QPA_PLATFORM:-offscreen}"
EOF

    if [ -n "$QT_LIB_DIR" ]; then
        cat >>"$wrapper" <<EOF
export LD_LIBRARY_PATH="$QT_LIB_DIR:/usr/lib/librk:\${LD_LIBRARY_PATH:-}"
EOF
    fi
    if [ -n "$QT_PLUGIN_DIR" ]; then
        cat >>"$wrapper" <<EOF
export QT_PLUGIN_PATH="$QT_PLUGIN_DIR:\${QT_PLUGIN_PATH:-}"
EOF
    fi

    cat >>"$wrapper" <<'EOF'

exec ./ifop_module "$@"
EOF

    chmod 0755 "$wrapper"
    log "已生成启动脚本: $wrapper（启动前 source /etc/profile）"
}

write_systemd_unit() {
    local unit_dir="/etc/systemd/system"
    local unit="$unit_dir/${SERVICE_NAME}.service"

    mkdir -p "$unit_dir"

    {
        cat <<EOF
[Unit]
Description=ifop_module Passenger Flow Controller (RV1126B)
Documentation=file://$REPO_ROOT/README.md
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
WorkingDirectory=$INSTALL_DIR
EOF
        if [ "$SKIP_CAN_INIT" -eq 0 ]; then
            # 前缀 '-'：CAN 初始化失败时不阻止主程序启动（便于无 CAN 硬件调试）
            echo "ExecStartPre=-$INSTALL_DIR/scripts/can-init.sh $CAN_IFACE"
        fi
        cat <<EOF
ExecStart=$INSTALL_DIR/ifop_module-run.sh
Restart=on-failure
RestartSec=5
User=root

Environment=QT_QPA_PLATFORM=offscreen
Environment=QT_XCB_GL_INTEGRATION=none

StandardOutput=journal
StandardError=journal
SyslogIdentifier=$SERVICE_NAME

[Install]
WantedBy=multi-user.target
EOF
    } >"$unit"

    log "已写入 systemd 单元: $unit"
}

# Buildroot BusyBox init：/etc/init.d/S99ifop_module
write_sysv_init() {
    local init_dir="/etc/init.d"
    local script="$init_dir/S99${SERVICE_NAME}"

    mkdir -p "$init_dir"

    {
        cat <<EOF
#!/bin/sh
# 由 deploy-service.sh 生成，请勿手工修改
### BEGIN INIT INFO
# Provides:          $SERVICE_NAME
# Required-Start:    \$network \$remote_fs
# Required-Stop:     \$network \$remote_fs
# Default-Start:     2 3 4 5
# Default-Stop:      0 1 6
# Short-Description: ifop_module passenger flow
### END INIT INFO

NAME=$SERVICE_NAME
DAEMON=$INSTALL_DIR/ifop_module-run.sh
PIDFILE=/var/run/\${NAME}.pid
WORKDIR=$INSTALL_DIR
EOF
        if [ "$SKIP_CAN_INIT" -eq 0 ]; then
            cat <<EOF
CAN_INIT=$INSTALL_DIR/scripts/can-init.sh
CAN_IFACE=$CAN_IFACE
EOF
        else
            cat <<'EOF'
CAN_INIT=
CAN_IFACE=
EOF
        fi
        cat <<'EOF'

start() {
    if [ -f "$PIDFILE" ] && kill -0 "$(cat "$PIDFILE")" 2>/dev/null; then
        echo "$NAME already running"
        return 0
    fi
    if [ -n "$CAN_INIT" ] && [ -x "$CAN_INIT" ]; then
        "$CAN_INIT" "$CAN_IFACE" || true
    fi
    mkdir -p /var/run
    cd "$WORKDIR" || exit 1
    # BusyBox 无 start-stop-daemon 时用后台 + pid 文件
    if command -v start-stop-daemon >/dev/null 2>&1; then
        start-stop-daemon -S -b -m -p "$PIDFILE" -x "$DAEMON"
    else
        "$DAEMON" >/var/log/${NAME}.log 2>&1 &
        echo $! >"$PIDFILE"
    fi
    echo "started $NAME"
}

stop() {
    if command -v start-stop-daemon >/dev/null 2>&1; then
        start-stop-daemon -K -p "$PIDFILE" -x "$DAEMON" 2>/dev/null || true
    elif [ -f "$PIDFILE" ]; then
        kill "$(cat "$PIDFILE")" 2>/dev/null || true
    fi
    rm -f "$PIDFILE"
    # 兜底：按可执行名杀
    if command -v pkill >/dev/null 2>&1; then
        pkill -f "$WORKDIR/ifop_module" 2>/dev/null || true
    fi
    echo "stopped $NAME"
}

case "$1" in
    start) start ;;
    stop) stop ;;
    restart) stop; sleep 1; start ;;
    *)
        echo "Usage: $0 {start|stop|restart}"
        exit 1
        ;;
esac
EOF
    } >"$script"

    chmod 0755 "$script"
    # 兼容部分发行版用 ifop_module 名（无 S99 前缀）
    ln -sfn "S99${SERVICE_NAME}" "$init_dir/${SERVICE_NAME}" 2>/dev/null || true
    log "已写入 SysV/BusyBox 启动脚本: $script"
}

write_service_unit() {
    local backend
    backend="$(detect_init_backend)"
    case "$backend" in
        systemd)
            write_systemd_unit
            ;;
        sysv)
            write_sysv_init
            ;;
        *)
            die "未检测到 systemd 或 /etc/init.d。请手动运行: $INSTALL_DIR/ifop_module-run.sh"
            ;;
    esac
}

stop_service_if_running() {
    local backend="${1:-}"
    [ -n "$backend" ] || backend="$(detect_init_backend)"
    case "$backend" in
        systemd)
            if systemctl is-active --quiet "$SERVICE_NAME" 2>/dev/null; then
                log "停止服务..."
                systemctl stop "$SERVICE_NAME" || true
            fi
            ;;
        sysv)
            if [ -x "/etc/init.d/S99${SERVICE_NAME}" ]; then
                log "停止服务..."
                "/etc/init.d/S99${SERVICE_NAME}" stop || true
            elif [ -x "/etc/init.d/${SERVICE_NAME}" ]; then
                log "停止服务..."
                "/etc/init.d/${SERVICE_NAME}" stop || true
            fi
            ;;
    esac
}

enable_and_maybe_start_service() {
    local backend="$1"

    case "$backend" in
        systemd)
            systemctl daemon-reload
            systemctl enable "$SERVICE_NAME"
            log "已启用开机自启: systemctl enable $SERVICE_NAME"
            if [ "$NO_START" -eq 0 ]; then
                systemctl start "$SERVICE_NAME"
                sleep 1
                if systemctl is-active --quiet "$SERVICE_NAME"; then
                    log "服务已启动"
                else
                    echo "[deploy] 警告: 服务未能保持运行，请检查: journalctl -u $SERVICE_NAME -n 50 --no-pager" >&2
                    exit 1
                fi
            else
                log "跳过启动（--no-start）。手动启动: systemctl start $SERVICE_NAME"
            fi
            ;;
        sysv)
            log "已启用开机自启: /etc/init.d/S99${SERVICE_NAME}（Buildroot/BusyBox 按文件名排序执行）"
            if [ "$NO_START" -eq 0 ]; then
                "/etc/init.d/S99${SERVICE_NAME}" start
                sleep 1
                if [ -f "/var/run/${SERVICE_NAME}.pid" ] \
                    && kill -0 "$(cat "/var/run/${SERVICE_NAME}.pid")" 2>/dev/null; then
                    log "服务已启动 (pid=$(cat /var/run/${SERVICE_NAME}.pid))"
                else
                    # start-stop-daemon 场景也可能无 pid 文件可读，再查进程
                    if pgrep -f "$INSTALL_DIR/ifop_module" >/dev/null 2>&1; then
                        log "服务已启动"
                    else
                        echo "[deploy] 警告: 服务未能保持运行，请检查: /var/log/${SERVICE_NAME}.log" >&2
                        exit 1
                    fi
                fi
            else
                log "跳过启动（--no-start）。手动启动: /etc/init.d/S99${SERVICE_NAME} start"
            fi
            ;;
    esac
}

print_deploy_summary() {
    local backend="$1"
    cat <<EOF

部署完成。

  安装目录:  $INSTALL_DIR
  服务名:    $SERVICE_NAME
  Init:      $backend
  Web 控制台: $INSTALL_DIR/web/console.html?host=<板端IP>&port=8081

EOF
    if [ "$backend" = systemd ]; then
        cat <<EOF
常用命令:
  systemctl status $SERVICE_NAME
  journalctl -u $SERVICE_NAME -f
  systemctl restart $SERVICE_NAME

EOF
    else
        cat <<EOF
常用命令:
  /etc/init.d/S99${SERVICE_NAME} start|stop|restart
  tail -f /var/log/${SERVICE_NAME}.log

EOF
    fi
}

uninstall_service() {
    require_root
    local backend
    backend="$(detect_init_backend)"
    local unit="/etc/systemd/system/${SERVICE_NAME}.service"
    local sysv="/etc/init.d/S99${SERVICE_NAME}"

    stop_service_if_running "$backend"

    if [ "$backend" = systemd ]; then
        if systemctl is-enabled --quiet "$SERVICE_NAME" 2>/dev/null; then
            log "禁用开机自启..."
            systemctl disable "$SERVICE_NAME" || true
        fi
        if [ -f "$unit" ]; then
            rm -f "$unit"
            systemctl daemon-reload || true
            log "已删除 $unit"
        fi
    fi

    if [ -f "$sysv" ] || [ -L "/etc/init.d/${SERVICE_NAME}" ] || [ -f "/etc/init.d/${SERVICE_NAME}" ]; then
        rm -f "$sysv" "/etc/init.d/${SERVICE_NAME}"
        log "已删除 SysV 启动脚本"
    fi
    rm -f "/var/run/${SERVICE_NAME}.pid"

    if [ -d "$INSTALL_DIR" ]; then
        if [ -t 0 ]; then
            read -r -p "是否删除安装目录 $INSTALL_DIR ? [y/N] " ans || ans=""
            case "$ans" in
                y|Y|yes|YES)
                    rm -rf "$INSTALL_DIR"
                    log "已删除 $INSTALL_DIR"
                    ;;
                *)
                    log "保留安装目录 $INSTALL_DIR"
                    ;;
            esac
        else
            log "非交互模式，保留安装目录 $INSTALL_DIR"
        fi
    fi

    log "卸载完成"
}

repair_installation() {
    require_root
    [ -x "$INSTALL_DIR/ifop_module" ] || die "未找到 $INSTALL_DIR/ifop_module，请先完整部署"

    detect_qt_paths "$INSTALL_DIR/ifop_module" || log "未额外探测 Qt 路径，将依赖 /etc/profile"

    verify_binary_libs "$INSTALL_DIR/ifop_module" || exit 1

    local backend
    backend="$(detect_init_backend)"
    stop_service_if_running "$backend"

    write_run_wrapper
    write_service_unit
    enable_and_maybe_start_service "$backend"
    if [ "$NO_START" -eq 0 ]; then
        log "服务已修复并启动"
    else
        log "修复完成"
    fi
}

main() {
    parse_args "$@"

    if [ "$UNINSTALL" -eq 1 ]; then
        uninstall_service
        exit 0
    fi

    if [ "$REPAIR" -eq 1 ]; then
        repair_installation
        exit 0
    fi

    require_root
    detect_source_dir
    verify_source

    if detect_qt_paths "$SOURCE_DIR/ifop_module"; then
        log "Qt 库目录: $QT_LIB_DIR"
        [ -n "$QT_PLUGIN_DIR" ] && log "Qt 插件目录: $QT_PLUGIN_DIR"
    else
        log "未额外探测 Qt 路径，启动时将 source /etc/profile 加载板端环境"
    fi

    verify_binary_libs "$SOURCE_DIR/ifop_module" || exit 1

    local backend
    backend="$(detect_init_backend)"
    log "检测到 init: $backend"
    stop_service_if_running "$backend"

    install_files
    write_run_wrapper
    write_service_unit
    enable_and_maybe_start_service "$backend"
    print_deploy_summary "$backend"
}

main "$@"
