addToLibrary({
  // The module broker and frame callbacks need the SDK's pthread commands.
  // Recent SDKs provide them as JS library constants, older 6.x releases
  // used preprocessor globals, and 5.x used string literals.
  // Read the library after preprocessing, when libpthread has been loaded.
  $bwCallHandlerCmd: LibraryManager.library.$CMD_CALL_HANDLER ??
    {{{ JSON.stringify(typeof CMD_CALL_HANDLER != 'undefined' ? CMD_CALL_HANDLER : "'callHandler'") }}},
  $bwRunCmd: LibraryManager.library.$CMD_RUN ??
    {{{ JSON.stringify(typeof CMD_RUN != 'undefined' ? CMD_RUN : "'run'") }}},
});
