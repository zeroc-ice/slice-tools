// Copyright (c) ZeroC, Inc.

import { workspace, Disposable, ExtensionContext, window } from "vscode";
import {
  Executable,
  LanguageClient,
  LanguageClientOptions,
  RevealOutputChannelOn,
  ServerOptions,
} from "vscode-languageclient/node";

// Create an output channel for the language server's trace information.
const traceOutputChannel = window.createOutputChannel("Slice", { log: true });

// The language client.
let client: LanguageClient | undefined;

/**
 * Create a new instance of LanguageClient.
 * @param {ServerOptions} serverOptions - The server options.
 * @param {LanguageClientOptions} clientOptions - The client options.
 * @returns {LanguageClient} - The created language client.
 */
const createClient = (
  serverOptions: ServerOptions,
  clientOptions: LanguageClientOptions
) => {
  return new LanguageClient("slice", "Slice", serverOptions, clientOptions);
};

const restartLanguageServer = async (context: ExtensionContext) => {
  if (client) {
    await client.stop();
    client = undefined;
  }

  await startLanguageServer(context);
};

/**
 * Set up handling for configuration changes.
 */
const handleConfigurationChanges = (context: ExtensionContext): Disposable => {
  return workspace.onDidChangeConfiguration(async (event) => {
    // Check if any configuration under 'slice' has changed
    if (event.affectsConfiguration("slice")) {
      const config = workspace.getConfiguration("slice");
      const enableLanguageServer = config.get<boolean>(
        "languageServer.enabled"
      );

      // Retrieve the 'slice.configurations' setting
      const configurations = config.get<unknown[]>("configurations");

      // Send the updated configuration to the language server
      if (client) {
        client.sendNotification("workspace/didChangeConfiguration", {
          settings: {
            slice: {
              configurations,
              enableLanguageServer,
            },
          },
        });
      }

      // Handle the enabling/disabling of the language server
      if (event.affectsConfiguration("slice.languageServer.enabled")) {
        if (enableLanguageServer && !client) {
          traceOutputChannel.info("Enabling language server...");
          await restartLanguageServer(context);
        } else if (!enableLanguageServer && client) {
          traceOutputChannel.info("Disabling language server...");
          await client.stop();
          client = undefined;
        }
      }
    }
  });
};

/**
 * Activate the extension.
 * @param {ExtensionContext} context - The extension context.
 */
export async function activate(context: ExtensionContext) {
  traceOutputChannel.info("Activating extension...");

  context.subscriptions.push(handleConfigurationChanges(context));
  traceOutputChannel.info("Successfully registered extension listeners.");

  const isLanguageServerEnabled = workspace.getConfiguration("slice").get<boolean>("languageServer.enabled");
  if (isLanguageServerEnabled) {
    await startLanguageServer(context);
  } else {
    traceOutputChannel.info("Skipping language server initialization due to 'languageServer.enabled'.");
  }
}

/**
 * Find and start the Slice language server.
 * @param {ExtensionContext} context - The extension context.
 */
async function startLanguageServer(context: ExtensionContext) {
  traceOutputChannel.info("Starting Slice language server...");

  const config = workspace.getConfiguration("slice");
  const configuration_sets = config.get<unknown[]>("configurations");

  try {
    const targets: Partial<Record<NodeJS.Platform, string>> = {
      darwin: "apple-darwin",
      win32: "pc-windows-msvc",
      linux: "unknown-linux-gnu",
    };

    const env = { ...process.env };
    let serverPath = process.env.SERVER_PATH;
    let builtInSlicePath = process.env.BUILT_IN_SLICE_PATH;
    if (!serverPath || !builtInSlicePath) {
      throw new Error("SERVER_PATH and BUILT_IN_SLICE_PATH must both be set.");
    }

    const isProduction = process.env.NODE_ENV === "production";
    if (isProduction) {
      const target = targets[process.platform];
      if (!target) {
        throw new Error(`Unsupported platform: ${process.platform}`);
      }
      const arch = process.arch === "arm64" ? "aarch64" : "x86_64";
      serverPath = context.extensionPath + `${serverPath}${arch}-${target}/release`;
      builtInSlicePath = context.extensionPath + builtInSlicePath;
    } else {
      serverPath += "debug";
      env.RUST_LOG = "debug";
    }

    const ext = process.platform === "win32" ? ".exe" : "";
    const run: Executable = {
      command: `${serverPath}/slice-language-server${ext}`,
      options: { env },
    };

    const serverOptions: ServerOptions = { run, debug: run };

    // Configure the language client options.
    const clientOptions: LanguageClientOptions = {
      documentSelector: [{ scheme: "file", language: "slice" }],
      synchronize: {
        fileEvents: workspace.createFileSystemWatcher("**/.clientrc"),
      },
      outputChannel: traceOutputChannel,
      revealOutputChannelOn: RevealOutputChannelOn.Never,
      initializationOptions: {
        builtInSlicePath: builtInSlicePath,
        configurations: configuration_sets,
      },
    };

    // Create and start the language client.
    client = createClient(serverOptions, clientOptions);
    traceOutputChannel.info("Language client created");

    // Start the client.
    await client.start();
    traceOutputChannel.info("Client started");

    // After the client is started, register the notification handler
    client.onNotification(
      "custom/showNotification",
      (params: ShowNotificationParams) => {
        switch (params.message_type) {
          case "Error":
            window.showErrorMessage(params.message);
            break;
          case "Warning":
            window.showWarningMessage(params.message);
            break;
          case "Info":
            window.showInformationMessage(params.message);
            break;
          default:
            traceOutputChannel.error(
              `Unknown notification type: ${params.message_type}`
            );
        }
      }
    );
  } catch (error) {
    traceOutputChannel.error(`Failed to start client: ${error}`);
    window.showErrorMessage(
      "Slice Language Server failed to start. See the trace for more information."
    );
  }
}

/**
 * Deactivate the extension.
 * @returns {Promise<void>} - A promise that resolves when the client has stopped.
 */
export async function deactivate(): Promise<void> {
  if (client) {
    await client.stop();
  }
}

interface ShowNotificationParams {
  message: string;
  message_type: "Error" | "Warning" | "Info";
}
