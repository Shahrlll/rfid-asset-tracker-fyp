// SPDX-License-Identifier: MIT
pragma solidity ^0.8.0;

/// @title  AssetTrackerV2
/// @notice Gas-optimized RFID asset and borrower tracking ledger for Ethereum Sepolia.
/// @dev    Compresses Asset storage from 5 slots (V1) to 2 slots (V2) to minimize
///         EIP-8037 state-creation gas penalties:
///           - Slot 0: isRegistered (1B) + isCheckedOut (1B) + timestamp (8B) = 10B packed
///           - Slot 1: currentUserUid (pre-warmed and kept non-zero across check-in/out cycles)
contract AssetTrackerV2 {

    // ==========================================
    // 1. TYPE DECLARATIONS
    // ==========================================

    /// @notice On-chain record for a registered physical RFID asset.
    /// @dev    Do not reorder fields; packing keeps metadata inside Slot 0.
    struct Asset {
        bool isRegistered;
        bool isCheckedOut;
        uint64 timestamp;
        string currentUserUid;
    }

    // ==========================================
    // 2. STATE VARIABLES
    // ==========================================

    /// @notice Maps an uppercase spaced RFID asset UID (e.g., "5B F8 8A 8E") to its Asset record.
    mapping(string => Asset) public assets;

    /// @notice Maps an uppercase spaced user card UID (e.g., "C4 8C 50 00") to authorization status.
    mapping(string => bool) public registeredUsers;

    // ==========================================
    // 3. EVENTS
    // ==========================================

    /// @notice Emitted when an Admin registers a new asset tag.
    /// @param uid       RFID UID of the newly registered asset.
    /// @param timestamp Block timestamp of registration (Unix seconds).
    event AssetRegistered(string uid, uint256 timestamp);

    /// @notice Emitted when an Admin authorizes a new user card.
    /// @param userUid   RFID UID of the newly registered user card.
    /// @param timestamp Block timestamp of registration (Unix seconds).
    event UserRegistered(string userUid, uint256 timestamp);

    /// @notice Emitted when an authorized user checks out an available asset.
    /// @param uid       RFID UID of the borrowed asset.
    /// @param userUid   RFID UID of the borrowing user.
    /// @param timestamp Block timestamp of check-out (Unix seconds).
    event AssetCheckedOut(string uid, string userUid, uint256 timestamp);

    /// @notice Emitted when the active borrower checks an asset back in.
    /// @param uid       RFID UID of the returned asset.
    /// @param userUid   RFID UID of the returning borrower.
    /// @param timestamp Block timestamp of check-in (Unix seconds).
    event AssetCheckedIn(string uid, string userUid, uint256 timestamp);

    // ==========================================
    // 4. EXTERNAL FUNCTIONS
    // ==========================================

    /// @notice Registers a new physical asset tag on the ledger.
    /// @dev    Writes "-" to currentUserUid to pre-warm Slot 1 during registration,
    ///         avoiding a 97,920-gas zero-to-non-zero write on the first check-out.
    /// @param _uid Uppercase hex RFID UID of the asset tag.
    function registerAsset(string calldata _uid) external {
        Asset storage asset = assets[_uid];
        require(!asset.isRegistered, "Asset is already registered!");

        asset.isRegistered   = true;
        asset.isCheckedOut   = false;
        asset.timestamp      = uint64(block.timestamp);
        asset.currentUserUid = "-";

        emit AssetRegistered(_uid, block.timestamp);
    }

    /// @notice Authorizes a new user RFID/matrix card for check-out and check-in operations.
    /// @param _userUid Uppercase hex RFID UID of the user card.
    function registerUser(string calldata _userUid) external {
        require(!registeredUsers[_userUid], "User is already registered!");

        registeredUsers[_userUid] = true;

        emit UserRegistered(_userUid, block.timestamp);
    }

    /// @notice Checks out an available asset and binds it to the borrowing user.
    /// @dev    Incurs zero new storage slot allocations because Slot 0 and Slot 1 are already warm.
    /// @param _uid     Uppercase hex RFID UID of the asset tag.
    /// @param _userUid Uppercase hex RFID UID of the authorized borrower.
    function checkoutAsset(string calldata _uid, string calldata _userUid) external {
        require(registeredUsers[_userUid], "User is not registered!");

        Asset storage asset = assets[_uid];
        require(asset.isRegistered, "Asset is not registered!");
        require(!asset.isCheckedOut, "Asset is already checked out!");

        asset.isCheckedOut   = true;
        asset.timestamp      = uint64(block.timestamp);
        asset.currentUserUid = _userUid;

        emit AssetCheckedOut(_uid, _userUid, block.timestamp);
    }

    /// @notice Checks in a borrowed asset, strictly enforcing original borrower ownership.
    /// @dev    Intentionally retains currentUserUid in Slot 1 instead of resetting to ""
    ///         so subsequent check-outs avoid triggering a new EIP-8037 storage slot allocation.
    ///         Active availability is governed solely by isCheckedOut.
    /// @param _uid     Uppercase hex RFID UID of the asset tag.
    /// @param _userUid Uppercase hex RFID UID of the user attempting check-in.
    function checkinAsset(string calldata _uid, string calldata _userUid) external {
        require(registeredUsers[_userUid], "User is not registered!");

        Asset storage asset = assets[_uid];
        require(asset.isRegistered, "Asset is not registered!");
        require(asset.isCheckedOut, "Asset is not checked out!");
        require(
            keccak256(bytes(asset.currentUserUid)) == keccak256(bytes(_userUid)),
            "Only borrower can check in!"
        );

        asset.isCheckedOut = false;
        asset.timestamp    = uint64(block.timestamp);

        emit AssetCheckedIn(_uid, _userUid, block.timestamp);
    }
}
