package serial

import (
	"bufio"
	"context"
	"encoding/json"
	"fmt"
	"runtime"
	"strings"
	"sync"
	"time"

	"go.bug.st/serial"
	"go.uber.org/zap"
)

// Config holds serial port settings.
type Config struct {
	PortPath string
	BaudRate int
	Simulate bool
}

// Manager handles serial port lifecycle, reading status and writing commands.
type Manager struct {
	cfg       Config
	logger    *zap.Logger
	statusCh  chan json.RawMessage
	commandCh chan json.RawMessage
	port      serial.Port
	mu        sync.Mutex
	connected bool
}

// NewManager creates a new serial manager.
func NewManager(cfg Config, logger *zap.Logger) *Manager {
	return &Manager{
		cfg:       cfg,
		logger:    logger.Named("serial"),
		statusCh:  make(chan json.RawMessage, 64),
		commandCh: make(chan json.RawMessage, 32),
	}
}

// StatusCh returns the channel that emits throttled status and ACK messages.
func (m *Manager) StatusCh() <-chan json.RawMessage {
	return m.statusCh
}

// CommandCh returns the channel to send commands to the serial port.
func (m *Manager) CommandCh() chan<- json.RawMessage {
	return m.commandCh
}

// Send writes a command to the serial port (or routes to sim handler).
func (m *Manager) Send(cmd json.RawMessage) {
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.cfg.Simulate {
		select {
		case m.commandCh <- cmd:
		default:
		}
		return
	}
	if m.port == nil {
		return
	}
	line := append(cmd, '\n')
	if _, err := m.port.Write(line); err != nil {
		m.logger.Warn("Serial write error", zap.Error(err))
	}
}

// Run starts the serial manager loop. Call in a goroutine.
func (m *Manager) Run(ctx context.Context) {
	if m.cfg.Simulate {
		m.runSimulated(ctx)
		return
	}

	for {
		select {
		case <-ctx.Done():
			return
		default:
		}

		portPath := m.cfg.PortPath
		if portPath == "" {
			portPath = m.autoDetect()
		}
		if portPath == "" {
			m.logger.Debug("No serial port found, retrying in 2s")
			select {
			case <-time.After(2 * time.Second):
				continue
			case <-ctx.Done():
				return
			}
		}

		if err := m.openAndRun(ctx, portPath); err != nil {
			m.logger.Warn("Serial session ended", zap.Error(err))
		}

		m.sendMeta(false, "")

		select {
		case <-time.After(1 * time.Second):
		case <-ctx.Done():
			return
		}
	}
}

func (m *Manager) autoDetect() string {
	ports, err := serial.GetPortsList()
	if err != nil {
		m.logger.Debug("Port enumeration failed", zap.Error(err))
		return ""
	}

	for _, p := range ports {
		switch runtime.GOOS {
		case "darwin":
			if strings.Contains(p, "tty.usbmodem") {
				return p
			}
		case "linux":
			if strings.HasPrefix(p, "/dev/ttyACM") {
				return p
			}
		}
	}
	return ""
}

func (m *Manager) openAndRun(ctx context.Context, portPath string) error {
	mode := &serial.Mode{
		BaudRate: m.cfg.BaudRate,
		DataBits: 8,
		Parity:   serial.NoParity,
		StopBits: serial.OneStopBit,
	}

	p, err := serial.Open(portPath, mode)
	if err != nil {
		return fmt.Errorf("open %s: %w", portPath, err)
	}

	m.mu.Lock()
	m.port = p
	m.connected = true
	m.mu.Unlock()

	m.logger.Info("Serial port opened", zap.String("port", portPath))
	m.sendMeta(true, portPath)

	defer func() {
		m.mu.Lock()
		m.port = nil
		m.connected = false
		m.mu.Unlock()
		p.Close()
		m.logger.Info("Serial port closed", zap.String("port", portPath))
	}()

	// Raw status channel (before throttle)
	rawCh := make(chan json.RawMessage, 64)

	// Reader goroutine
	readerDone := make(chan error, 1)
	go func() {
		scanner := bufio.NewScanner(p)
		for scanner.Scan() {
			line := scanner.Bytes()
			if len(line) == 0 {
				continue
			}
			if !json.Valid(line) {
				continue
			}

			msg := make(json.RawMessage, len(line))
			copy(msg, line)

			// ACKs go directly (no throttle)
			if isACK(line) {
				select {
				case m.statusCh <- msg:
				default:
				}
			} else {
				select {
				case rawCh <- msg:
				default:
					// Drop oldest if full
					select {
					case <-rawCh:
					default:
					}
					rawCh <- msg
				}
			}
		}
		readerDone <- scanner.Err()
	}()

	// Writer goroutine
	writerDone := make(chan error, 1)
	go func() {
		for {
			select {
			case cmd := <-m.commandCh:
				m.mu.Lock()
				if m.port != nil {
					line := append(cmd, '\n')
					_, err := m.port.Write(line)
					if err != nil {
						m.mu.Unlock()
						writerDone <- err
						return
					}
				}
				m.mu.Unlock()
			case <-ctx.Done():
				writerDone <- nil
				return
			}
		}
	}()

	// Throttle loop: 50Hz → 20Hz
	throttleDone := make(chan struct{})
	go func() {
		defer close(throttleDone)
		ticker := time.NewTicker(50 * time.Millisecond)
		defer ticker.Stop()
		var latest json.RawMessage
		for {
			select {
			case msg := <-rawCh:
				latest = msg
			case <-ticker.C:
				if latest != nil {
					select {
					case m.statusCh <- latest:
					default:
					}
					latest = nil
				}
			case <-ctx.Done():
				return
			}
		}
	}()

	// Wait for reader or writer to finish
	select {
	case err := <-readerDone:
		return fmt.Errorf("reader: %w", err)
	case err := <-writerDone:
		return fmt.Errorf("writer: %w", err)
	case <-ctx.Done():
		return nil
	}
}

func (m *Manager) sendMeta(connected bool, port string) {
	msg := map[string]interface{}{
		"meta":   "connected",
		"serial": connected,
		"sim":    m.cfg.Simulate,
		"port":   port,
	}
	data, _ := json.Marshal(msg)
	select {
	case m.statusCh <- json.RawMessage(data):
	default:
	}
}

func isACK(data []byte) bool {
	// Quick check: ACK messages contain "ack" key
	return len(data) > 5 && strings.Contains(string(data), `"ack"`)
}
