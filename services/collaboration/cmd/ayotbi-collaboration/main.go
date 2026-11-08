package main

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net"
	"net/http"
	"os"
	"os/signal"
	"path/filepath"
	"syscall"
	"time"

	"github.com/jackc/pgx/v5/pgxpool"
	"github.com/whizzkid1452/ayotbi/collaboration"
)

func main() {
	if filepath.Base(os.Args[0]) == "pre-receive" {
		if err := collaboration.RunReceiveHook(context.Background(), os.Stdin, os.Stderr); err != nil {
			fmt.Fprintln(os.Stderr, err.Error())
			os.Exit(1)
		}
		return
	}

	if err := run(); err != nil {
		slog.Error("collaboration service stopped", "reason", err.Error())
		os.Exit(1)
	}
}

func run() error {
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	startup, cancel := context.WithTimeout(ctx, 30*time.Second)
	defer cancel()

	dsn := os.Getenv("AYOTBI_DATABASE_URL")
	if dsn == "" {
		return errors.New("AYOTBI_DATABASE_URL is required")
	}
	pool, err := pgxpool.New(startup, dsn)
	if err != nil {
		return errors.New("invalid database configuration")
	}
	defer pool.Close()

	if err := collaboration.Migrate(startup, pool); err != nil {
		return errors.New("database migration failed")
	}

	address := os.Getenv("AYOTBI_LISTEN")
	if address == "" {
		address = "127.0.0.1:8080"
	}
	host, _, err := net.SplitHostPort(address)
	if err != nil || net.ParseIP(host) == nil || !net.ParseIP(host).IsLoopback() {
		return errors.New("AYOTBI_LISTEN must bind to a loopback IP behind the TLS proxy")
	}

	executable, err := os.Executable()
	if err != nil {
		return errors.New("service executable path unavailable")
	}

	handler, err := collaboration.NewServer(startup, pool, collaboration.Config{
		Origin: os.Getenv("AYOTBI_ORIGIN"), Issuer: os.Getenv("AYOTBI_OIDC_ISSUER"),
		ClientID: os.Getenv("AYOTBI_OIDC_CLIENT_ID"), ClientSecret: os.Getenv("AYOTBI_OIDC_CLIENT_SECRET"),
		BootstrapEmail: os.Getenv("AYOTBI_BOOTSTRAP_EMAIL"), AllowLoopbackHTTP: os.Getenv("AYOTBI_ALLOW_LOOPBACK_HTTP") == "1",
		ProjectToolPath:       os.Getenv("AYOTBI_PROJECT_TOOL"),
		ReceiveHookExecutable: executable,
		Renderer:              collaboration.RendererConfig{Executable: os.Getenv("AYOTBI_RENDER_WORKER"), PluginRegistry: os.Getenv("AYOTBI_RENDER_PLUGIN_REGISTRY")},
		Git:                   collaboration.GitConfig{Root: os.Getenv("AYOTBI_GIT_ROOT"), Executable: os.Getenv("AYOTBI_GIT_EXECUTABLE")},
		S3:                    collaboration.S3Config{Bucket: os.Getenv("AYOTBI_S3_BUCKET"), Region: os.Getenv("AYOTBI_S3_REGION"), Endpoint: os.Getenv("AYOTBI_S3_ENDPOINT")},
	})
	if err != nil {
		return err
	}

	defer handler.Close()
	renderContext, stopRenderer := context.WithCancel(ctx)
	rendererDone := make(chan struct{})
	go func() { defer close(rendererDone); handler.RunReviewRenderer(renderContext) }()
	defer func() { stopRenderer(); <-rendererDone }()

	server := &http.Server{Addr: address, Handler: handler, ReadHeaderTimeout: 5 * time.Second, IdleTimeout: time.Minute, MaxHeaderBytes: 32 << 10}
	done := make(chan error, 1)
	go func() { done <- server.ListenAndServe() }()
	slog.Info("collaboration service listening", "address", address)

	select {
	case err := <-done:
		return err
	case <-ctx.Done():
		shutdown, finish := context.WithTimeout(context.Background(), 10*time.Second)
		defer finish()
		return server.Shutdown(shutdown)
	}
}
