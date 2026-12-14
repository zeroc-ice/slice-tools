// Copyright (c) ZeroC, Inc.

import { workspace, Disposable, ExtensionContext, window } from "vscode";
import {
  Executable,
  LanguageClient,
  LanguageClientOptions,
  RevealOutputChannelOn,
  ServerOptions,
} from "vscode-languageclient/node";
import { existsSync } from "fs";
import * as path from "path";

// Create an output channel for the language server's trace information.
const traceOutputChannel = window.createOutputChannel("Slice", { log: true });

// The language client for .slice files.
let client: LanguageClient | undefined;

// The language client for .ice files.
let iceClient: LanguageClient | undefined;

const isProduction = process.env.NODE_ENV === "production";

/**
 * Returns the Rust target triple of this platform, which names the directory of its language servers.
 */
const targetTriple = () => {
  const targets: Partial<Record<NodeJS.Platform, string>> = {
    darwin: "apple-darwin",
    win32: "pc-windows-msvc",
    linux: "unknown-linux-gnu",
  };
  const target = targets[process.platform];
  if (!target) {
    throw new Error(`Unsupported platform: ${process.platform}`);
  }
  const arch = process.arch === "arm64" ? "aarch64" : "x86_64";
  return `${arch}-${target}`;
};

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

const stopLanguageServers = async () => {
  await client?.stop();
  client = undefined;
  await iceClient?.stop();
  iceClient = undefined;
};

const restartIceClient = async (context: ExtensionContext) => {
  await iceClient?.stop();
  iceClient = undefined;
  await startIceClient(context);
};

const restartLanguageServer = async (context: ExtensionContext) => {
  await stopLanguageServers();
  await startLanguageServer(context);
};

/**
 * Start the Ice language server for .ice files. Not every platform the extension supports has one.
 */
const startIceClient = async (context: ExtensionContext) => {
  try {
    let serverPath = process.env.ICE_SERVER_PATH;
    if (!serverPath) {
      throw new Error("ICE_SERVER_PATH must be set.");
    }

    // The Slice files of Ice, such as Ice/Identity.ice, packaged with the extension.
    const builtInDirectories: string[] = [];
    if (isProduction) {
      serverPath = context.extensionPath + `${serverPath}${targetTriple()}/release`;
      builtInDirectories.push(path.join(context.extensionPath, "ice", "slice"));
    }

    // The Ice language server reads the include directories when it starts. Each workspace folder has its own, and
    // relative ones are resolved against that folder.
    const workspaceFolders = (workspace.workspaceFolders ?? []).map((folder) => ({
      uri: folder.uri.toString(),
      includeDirectories: [
        ...workspace
          .getConfiguration("slice.ice", folder.uri)
          .get<string[]>("includeDirectories", [])
          .map((directory) => path.resolve(folder.uri.fsPath, directory)),
        ...builtInDirectories,
      ],
    }));

    // A file outside every workspace folder has no folder to resolve a relative directory against.
    const includeDirectories = [
      ...workspace
        .getConfiguration("slice.ice")
        .get<string[]>("includeDirectories", [])
        .filter((directory) => path.isAbsolute(directory)),
      ...builtInDirectories,
    ];

    const ext = process.platform === "win32" ? ".exe" : "";
    const command = path.join(serverPath, `ice-language-server${ext}`);
    if (!existsSync(command)) {
      traceOutputChannel.info(`No Ice language server at ${command}.`);
      return;
    }

    const run: Executable = { command };
    iceClient = new LanguageClient(
      "ice",
      "Ice",
      { run, debug: run },
      {
        documentSelector: [{ scheme: "file", language: "ice" }],
        outputChannel: traceOutputChannel,
        revealOutputChannelOn: RevealOutputChannelOn.Never,
        initializationOptions: { includeDirectories, workspaceFolders },
      }
    );
    await iceClient.start();
    traceOutputChannel.info("Ice client started");
  } catch (error) {
    traceOutputChannel.error(`Failed to start Ice client: ${error}`);
    window.showErrorMessage(
      "Ice Language Server failed to start. See the trace for more information."
    );
  }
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
          await stopLanguageServers();
        }
      } else if (
        event.affectsConfiguration("slice.ice") &&
        enableLanguageServer
      ) {
        await restartIceClient(context);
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
  // The Ice language server reads the workspace folders when it starts.
  context.subscriptions.push(
    workspace.onDidChangeWorkspaceFolders(async () => {
      if (iceClient) {
        await restartIceClient(context);
      }
    })
  );
  traceOutputChannel.info("Successfully registered extension listeners.");

  const isLanguageServerEnabled = workspace.getConfiguration("slice").get<boolean>("languageServer.enabled");
  if (isLanguageServerEnabled) {
    await startLanguageServer(context);
  } else {
    traceOutputChannel.info("Skipping language server initialization due to 'languageServer.enabled'.");
  }
}

/**
 * Find and start the Slice and Ice language servers.
 * @param {ExtensionContext} context - The extension context.
 */
async function startLanguageServer(context: ExtensionContext) {
  traceOutputChannel.info("Starting Slice language server...");

  const config = workspace.getConfiguration("slice");
  const configuration_sets = config.get<unknown[]>("configurations");

  await startIceClient(context);

  try {
    const env = { ...process.env };
    let serverPath = process.env.SERVER_PATH;
    let builtInSlicePath = process.env.BUILT_IN_SLICE_PATH;
    if (!serverPath || !builtInSlicePath) {
      throw new Error("SERVER_PATH and BUILT_IN_SLICE_PATH must both be set.");
    }

    if (isProduction) {
      serverPath = context.extensionPath + `${serverPath}${targetTriple()}/release`;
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
  await stopLanguageServers();
}

interface ShowNotificationParams {
  message: string;
  message_type: "Error" | "Warning" | "Info";
}
