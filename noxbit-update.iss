#include "it_download.iss"

#define AppVendor 		"NoxBit"
#define AppName 		"NoxBit"
#define AppPublisher 	"NoxBit"
#define AppURL 			"https://noxbit.com"
#define AppSupportURL 	"https://noxbit.com/#contacts"
#define AppUpdatesURL 	"https://noxbit.com/#download"
#define AppID 			"{B4F34ABD-3329-4F24-9B0A-23E58A682418}"
#define DownloadPath	"http://download.noxbit.com/"
#define AccountPath 	"https://account.noxbit.com/api/user/view"
#define AppVersionFile 	"version.txt"
#define AppSetupFile 	"noxbit-setup.exe"
#define UPDVersion 		"1.0.0.0"

[Setup]
AppName={#AppName}
AppVerName={#AppName}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppURL}
AppSupportURL={#AppSupportURL}
AppUpdatesURL={#AppUpdatesURL}
AppID={{#AppID}

PrivilegesRequired=none
DefaultDirName={pf}\{#AppName}
DefaultGroupName={#AppName}
OutputBaseFilename=noxbit-update
DisableWelcomePage=true
DisableDirPage=true
DisableProgramGroupPage=true

VersionInfoCopyright={#AppVendor}
VersionInfoProductName={#AppName}
VersionInfoVersion={#UPDVersion}
VersionInfoCompany={#AppVendor}
VersionInfoProductVersion={#UPDVersion}
AppCopyright=Copyright © 2015-2017 NoxBit
SetupLogging=false
Uninstallable=false
ArchitecturesInstallIn64BitMode=x64

[Code]
//
//	DESCRIPTION:
//			System function for return exit_code to caller
//
procedure ExitProcess(exitCode:integer);
  external 'ExitProcess@kernel32.dll stdcall';


//
// DESCRIPTION:
// 			Get number of {#AppName} version from server
//
function GetVersion(var Response: String): Integer;
var
	WinHttpRequest: Variant;
begin
	try
		WinHttpRequest := CreateOleObject('WinHttp.WinHttpRequest.5.1');
		WinHttpRequest.Open('GET', '{#DownloadPath}' + '{#AppVersionFile}', False);
		WinHttpRequest.Send;
		Result := WinHttpRequest.Status;
		Response := WinHttpRequest.ResponseText;
	except
		Result := -1;
		Log(GetExceptionMessage);
	end;
end;


//
// DESCRIPTION:
// 			Perform validation of {#AppName} login information
//
function ValidateAccInfo(var Response: String; Login: String; Pwd: String): Integer;
var
	WinHttpRequest: Variant;
begin
	try
		WinHttpRequest := CreateOleObject('WinHttp.WinHttpRequest.5.1');
		WinHttpRequest.Open('GET', '{#AccountPath}', False);
		WinHttpRequest.SetCredentials(Login, Pwd, 0);
		WinHttpRequest.Send;
		Result := WinHttpRequest.Status;
		Response := WinHttpRequest.ResponseText;
	except
		Result := -1;
		Log(GetExceptionMessage);
	end;
end;


//
// DESCRIPTION:
// 			Parse version string
//
procedure Explode(var Dest: TArrayOfString; Text: String; Separator: String);
var
  i, p: Integer;
begin
	i := 0;
	repeat
		SetArrayLength(Dest, i+1);
		p := Pos(Separator, Text);
		if ( p > 0 ) then
		begin
			Dest[i] := Copy(Text, 1, p-1);
			//Text := Copy(Text, p + Length(Separator), Length(Text));
			Delete(Text, 1, p);
			i := i + 1;
		end
		else
		begin
			Dest[i] := Text;
			Text := '';
		end;
	until Length(Text)=0;
end;


//
// DESCRIPTION:
//			Checking of availability of newer version of {#AppName}
//
//			0 - No New Updates (STM-Tray generate MSG Box)
//			1 - New update available
//			2 - System error
//
function CheckUpdates(Tray: Boolean): Integer;
var
	Text, Response, TmpDir : String;
	cli, srv : TArrayOfString;
	i, len, status: Integer;
begin
	// Init Download module
	ITD_Init();

	// Remove old setup.exe from TEMP dir
	TmpDir := GetTempDir();
	DeleteFile(TmpDir + '\' + '{#AppSetupFile}');

	// Get install location of {#AppName} client
	if	( RegValueExists(HKEY_LOCAL_MACHINE,  'Software\{#AppVendor}', 'InstallPath') = False ) then
	begin
		Log('Registry key "HKLM\Software\{#AppVendor}\InstallPath" not found');
		MsgBox('{#AppName} is not installed!', mbError, MB_OK);
		Result := 2;
		exit;
	end

	Log('Registry key "HKLM\Software\{#AppVendor}\InstallPath" found');
	Log('Download path: {#DownloadPath}' + '{#AppSetupFile}');

	// Get current version number from server
	if ( GetVersion(Response) = -1 ) then
	begin
		Log('Error occurs while checking updates for {#AppName}');
		MsgBox('Error occurs while checking updates for {#AppName}', mbError, MB_OK);
		Result := 2;
		exit;
	end;

	Log('Last version: ' + Response);

	// Get current installed version number
	if ( RegQueryStringValue(HKEY_LOCAL_MACHINE,  'Software\{#AppVendor}', 'Version', Text) = False) then
	begin
		Log('Error occurs while checking currently installed version of {#AppName}');
		Log('Key HKLM\Software\{#AppVendor} not found');
		Result := 2;
		exit;
	end;

	Log('Currently installed version: ' + Text);

	// Parse Response
	// Respose structure:
	// 			<major>.<minor>.<build>.<release>
	// After parsing we get array of stings:
	//		0	<major>
	//		1	<minor>
	//		2	<build>
	//		3	<release>
	Explode(srv, Response,'.');
	Explode(cli, Text, '.');
	len := GetArrayLength(srv);

	// Compare versions
	status := 0;
	for i := 0 to len-1 do
	begin
		if CompareText(srv[i], cli[i]) > 0 then
		begin
			break;
		end;
		// It is not possible, but client has newer version installed than available in the server
		if CompareText(cli[i], srv[i]) > 0 then
		begin
			status := 1;
			break;
		end;
	end;

	if ( status = 0 ) and ( i < len ) then
	begin
		status := MsgBox('New version of {#AppName} ('+ srv[0] + '.' + srv[1] + '.' + srv[2] + '.' + srv[3] +') is available!' #13#10 'Do you want to download it now?', mbConfirmation, MB_YESNO);
		// Download setup file
		if ( status = IDYES ) then
		begin
			if ( ITD_DownloadFile('{#DownloadPath}' + '{#AppSetupFile}', TmpDir + '\' + '{#AppSetupFile}') <> ITDERR_SUCCESS ) then
			begin
				Log('Error occurs while downloading new version of {#AppName}');
				MsgBox('Error occurs while downloading new version of {#AppName}', mbError, MB_OK);
				Result := 2;
				exit;
			end;
			Exec(TmpDir + '\' + '{#AppSetupFile}', '', '', SW_SHOW, ewNoWait, status);
		end;
		Result := 1;
		exit;
	end
	Result := 0;
end;


//
// DESCRIPTION:
//			Checking of availability of newer version of {#AppName}
//
function CheckAccount(login, pass: String): Integer;
var
	Response : String;
	status : Integer;
	uid : Cardinal;
begin

	// Validate user account and get UID
	status := ValidateAccInfo(Response, login, pass);

	// Any exception
	if ( status = -1 ) then
	begin
		Log('Cannot check account information');
		MsgBox('Cannot check account information', mbError, MB_OK);
		Result := 2;
		exit;
	end;

	Log('Connected to {#AccountPath}. Account checked');

	// Unauthorized
	if ( status = 401 ) then
	begin
		Log('Invalid  login information. 401 Unauthorized');
		MsgBox('Invalid  login information', mbError, MB_OK);
		Result := 4;
		exit;
	end;

	// 200 OK - Get UID from responce and save it to registry
	status := Pos('_uid":', Response) + Length('_uid":');
	uid := StrToInt(Copy(Response, status, Pos(',"', Response) - status));
	Log('Validation success. 200 OK');

	// Save UID and pass to registry;
	if ( RegWriteDWordValue(HKEY_LOCAL_MACHINE,  'Software\{#AppVendor}', 'UserName', uid) = False ) then
	begin
		Log('Writing UID failure');
		Result := 2;
		exit;
	end;

	// Save UID and pass to registry;
	if ( RegWriteStringValue(HKEY_LOCAL_MACHINE,  'Software\{#AppVendor}', 'Password', GetSHA1OfString(IntToStr(uid) + pass)) = False ) then
	begin
		Log('Writing Pass failure');
		Result := 2;
		exit;
	end;

	Log('UID + pass registry data updated');
	Result := 1;
end;


//
// DESCRIPTION:
// 			Check of newer {#AppName} client in the server
//			Validate account information
//
function InitializeSetup : Boolean;
var
	Text, Response, tmp_dir,
	param, req, login, pass: String;
	cli, srv : TArrayOfString;
	i, len, status: Integer;
	uid : Cardinal;
begin

	Result := not CheckForMutexes('{{#AppID}');
	// if this is the only instance of the setup, create our mutex
	if Result then
		CreateMutex('{{#AppID}')
	else // otherwise tell the user the setup will exit
	begin
		MsgBox('Another instance is running. Setup will exit.', mbError, MB_OK);
		exit;
	end;

	// Check command line params
	status := ParamCount() - 1;

	// TEMP
	//
	//	noxbit-update.exe
	//	noxbit-update.exe -auth -login=email -pass=password
	//
	// check_updates()
	// validate_info()

	// Validate account info section
	if ( status > 2 ) then
	begin
		// Parse params
		req	:= ParamStr(1+1);

		// Get Login
		param := ParamStr(2+1);
		login := Copy(param, Pos('-login=', param) + Length('-login='), Length(param) - Length('-login='));

		// Get Pass
		param := ParamStr(3+1);
		pass  := Copy(param, Pos('-pass=', param) + Length('-pass='), Length(param) - Length('-pass='));

		// Check params
		if  ( (req <> '-auth') ) or
			( (req = '-auth') and ( (length(login) = 0) or (length(pass) = 0) ) ) then
		begin
			Log('Invalid params');
			ExitProcess(0);
		end;

		status := CheckAccount(login, pass);
		ExitProcess(status);
	end;

	// Check new updates section
	status := CheckUpdates(False);
	ExitProcess(status);
end;
